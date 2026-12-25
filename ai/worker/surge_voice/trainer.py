"""Bucle de entrenamiento (procedimiento de RVC v2, implementacion propia).

- Parte de los modelos preentrenados G/D de la frecuencia elegida.
- AdamW (lr 1e-4, betas 0,8/0,99), decaimiento exponencial 0,999875 por
  epoca, perdida mel x45, KL x1, coincidencia de rasgos y adversaria.
- Orden de los lotes fijado por (semilla + epoca); el estado aleatorio de
  PyTorch se guarda en cada punto de control, asi que pausar y reanudar da
  exactamente el mismo resultado que entrenar de corrido.
- Pausa: si aparece el archivo `pause_file`, termina el paso en curso,
  guarda el punto de control y sale.
- Validacion al final de cada epoca: la voz reservada se reconstruye desde
  su espectrograma y se mide la distancia mel (L1, menor es mejor).

Modo natural (`natural`: true, el que usa la app). El aprendizaje es el
mismo (se probaron perdidas propias contra el pitido metalico y con varias
ventanas, y la voz salia peor: ese defecto se quita al convertir, en
natural.steady) y ademas:
- media movil de los pesos (EMA): suena mas estable que el ultimo paso;
- cada epoca se convierte de verdad la voz reservada, como en una cancion, y
  se guarda aparte la mejor copia (checkpoints/best.pt), que es la que se
  exporta: entrenar de mas ya no estropea la voz;
- con `auto`: true para solo cuando lleva un buen rato sin mejorar;
- deja en checkpoints/preview.wav una frase con la mejor copia.
"""
import contextlib
import gc
import math
import os
import re
import time

import numpy as np
import torch
import torch.nn.functional as F

from . import natural as nat
from .audio_io import read_wav, write_wav_float
from .autobase import replace
from .dataset import read_filelist
from .mel import FINE, NORMAL, mel_from_spec, mel_spectrogram, spectrogram
from .pipeline import f0_to_coarse
from .train_model import (
    CONFIGS,
    MultiPeriodDiscriminator,
    TrainSynth,
    discriminator_loss,
    feature_loss,
    generator_loss,
    kl_loss,
    slice_frames,
)

C_MEL, C_KL = 45.0, 1.0
LR, BETAS, EPS, LR_DECAY = 1e-4, (0.8, 0.99), 1e-9, 0.999875
MAX_FRAMES = 900
LOSS_KEYS = ("loss_mel", "loss_kl", "loss_fm", "loss_gen", "loss_disc")
CKPT = "latest.pt"
BEST = "best.pt"
PREVIEW = "preview.wav"  # y preview_real.wav: las mismas frases en la voz de verdad
EMA_DECAY = 0.998
MIN_GAIN = 0.002  # mejora relativa para dar por buena una epoca nueva
CACHE_BYTES = 1 << 30
# Como se entrena una voz (1.18). Va apuntado en el punto de control y en la voz guardada; lo que no lo lleva apuntado es de antes y sigue como estaba.
#  line: el tono va unido de vocal a vocal en vez de caer a cero en las consonantes sordas (natural.bridge)
#  fine: tambien se aprende el detalle flojo de los agudos (mel.FINE)
#  clean: en cuantas de las ultimas capas del generador se quita el «aliasing» (synth.clean_lrelu)
RECIPE = {"line": True, "fine": True, "clean": 2}
BEFORE = {"line": False, "fine": False, "clean": 0}


class Data:
    def __init__(self, ds_dir, hop, line=False):
        self.dir, self.hop, self.line = ds_dir, hop, line
        self.cache, self.bytes = {}, 0

    def item(self, pid):
        """Un trozo del dataset; se queda en memoria (hasta 1 GB) para no leer el disco en cada epoca."""
        it = self.cache.get(pid)
        if it is None:
            it = self._read(pid)
            size = sum(a.nbytes for a in it[:4])
            if self.bytes + size <= CACHE_BYTES:
                self.cache[pid] = it
                self.bytes += size
        return it

    def _read(self, pid):
        wav, _ = read_wav(os.path.join(self.dir, "0_gt", pid + ".wav"))
        wav = wav[:, 0]
        feat = np.repeat(np.load(os.path.join(self.dir, "3_feature768", pid + ".npy"), allow_pickle=False), 2, axis=0)
        pitch = np.load(os.path.join(self.dir, "2a_f0", pid + ".npy"), allow_pickle=False)
        pitchf = np.load(os.path.join(self.dir, "2b_f0nsf", pid + ".npy"), allow_pickle=False)
        if self.line:  # en el disco se queda con sus ceros: por ellos se sabe despues como canta (manner.py)
            pitchf = nat.bridge(pitchf)
            pitch = f0_to_coarse(pitchf.copy())
        n = min(len(feat), len(pitch), len(pitchf), MAX_FRAMES, len(wav) // self.hop)
        return wav[: n * self.hop], feat[:n], pitch[:n], pitchf[:n], n

    def batch(self, pids, device):
        items = [self.item(p) for p in pids]
        b, t = len(items), max(it[4] for it in items)
        phone = torch.zeros(b, t, items[0][1].shape[1])
        pitch = torch.zeros(b, t, dtype=torch.long)
        pitchf = torch.zeros(b, t)
        wav = torch.zeros(b, t * self.hop)
        lens = torch.zeros(b, dtype=torch.long)
        for i, (w, f, p, pf, n) in enumerate(items):
            phone[i, :n] = torch.from_numpy(f)
            pitch[i, :n] = torch.from_numpy(p.astype(np.int64))
            pitchf[i, :n] = torch.from_numpy(pf.astype(np.float32))
            wav[i, : n * self.hop] = torch.from_numpy(w)
            lens[i] = n
        return [x.to(device) for x in (phone, pitch, pitchf, wav, lens)]


def _cfg(req, sr_name):
    if req.get("config"):
        return req["config"]
    if sr_name not in CONFIGS:
        raise ValueError("Frecuencia no admitida: %s" % sr_name)
    return CONFIGS[sr_name]


def _save(path, obj):
    tmp = path + ".tmp"
    torch.save(obj, tmp)
    replace(tmp, path)


def card_precision(name, major):
    """La precision con la que va mejor cada tarjeta. PyTorch dice que hay bf16 tambien cuando solo lo imita: en una RTX 20
    entrenaria mucho mas despacio. Esas, fp16. Las GTX 16 dan resultados rotos (NaN) con fp16: ahi, fp32."""
    if major >= 8:  # RTX 30 en adelante: bf16 de verdad
        return "bf16"
    return "fp16" if re.search(r"\b(RTX|TITAN|Tesla|V100|T4)\b", name, re.I) else "fp32"


class Amp:
    """Precision mixta. dtype None = fp32 (sin cambios). En CUDA, fp16 usa GradScaler; bf16 no lo necesita.
    En CPU se admite bf16 (sirve para probar esta ruta sin GPU)."""

    def __init__(self, device, precision="fp32"):
        self.device_type = "cuda" if str(device).startswith("cuda") else "cpu"
        self.dtype = None
        if precision == "auto":
            if self.device_type == "cuda":
                card = torch.cuda.get_device_properties(0)
                precision = card_precision(card.name, card.major)
            else:
                precision = "fp32"
        if precision == "fp16":
            if self.device_type != "cuda":
                raise ValueError("La precisión fp16 solo se admite en GPU.")
            self.dtype = torch.float16
        elif precision == "bf16":
            self.dtype = torch.bfloat16
        elif precision != "fp32":
            raise ValueError("Precisión no admitida: %s" % precision)
        self.name = precision
        use_scaler = self.dtype == torch.float16
        self.scalerD = torch.amp.GradScaler("cuda") if use_scaler else None
        self.scalerG = torch.amp.GradScaler("cuda") if use_scaler else None

    def ctx(self):
        if self.dtype is None:
            return contextlib.nullcontext()
        return torch.autocast(device_type=self.device_type, dtype=self.dtype)

    def backward(self, loss, scaler):
        (scaler.scale(loss) if scaler is not None else loss).backward()

    def step(self, opt, scaler):
        if scaler is not None:
            scaler.step(opt)
            scaler.update()
        else:
            opt.step()

    def state(self):
        return {k: v.state_dict() for k, v in (("scalerD", self.scalerD), ("scalerG", self.scalerG)) if v is not None}

    def load(self, st):
        for k in ("scalerD", "scalerG"):
            if st and k in st and getattr(self, k) is not None:
                getattr(self, k).load_state_dict(st[k])


def _rng_get(device):
    st = {"cpu": torch.get_rng_state()}
    if str(device).startswith("cuda"):
        st["cuda"] = torch.cuda.get_rng_state(torch.device(device))
    return st


def _rng_set(st, device):
    torch.set_rng_state(st["cpu"])
    if "cuda" in st:
        torch.cuda.set_rng_state(st["cuda"], torch.device(device))


def _g_forward(G, cfg, phone, pitch, pitchf, wav, lens, amp):
    seg, floor = cfg["segment"] // cfg["hop"], cfg.get("floor", NORMAL)
    sid = torch.zeros(phone.shape[0], dtype=torch.long, device=phone.device)
    spec = spectrogram(wav, cfg["n_fft"], cfg["hop"], cfg["win"], floor)
    with amp.ctx():
        o, ids, y_mask, (_z, z_p, m_p, logs_p, _m_q, logs_q) = G(phone, lens, pitch, pitchf, spec, lens, sid)
    o = o.float()
    mel = mel_from_spec(spec, cfg["sr"], cfg["n_fft"], cfg["n_mels"], floor=floor)
    y_mel = slice_frames(mel, ids, seg)
    w = slice_frames(wav.unsqueeze(1), ids * cfg["hop"], cfg["segment"])
    return o, w, y_mel, y_mask, (z_p.float(), m_p.float(), logs_p.float(), logs_q.float())


def _g_loss(D, cfg, o, w, y_mel, y_mask, lat, amp):
    z_p, m_p, logs_p, logs_q = lat
    y_hat_mel = mel_spectrogram(o.squeeze(1), cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"], floor=cfg.get("floor", NORMAL))
    with amp.ctx():
        r, g, fr, fg = D(w, o)
    r, g = [x.float() for x in r], [x.float() for x in g]
    fr = [[x.float() for x in l] for l in fr]
    fg = [[x.float() for x in l] for l in fg]
    loss_mel = F.l1_loss(y_mel, y_hat_mel) * C_MEL
    loss_kl = kl_loss(z_p, logs_q, m_p, logs_p, y_mask) * C_KL
    loss_fm = feature_loss(fr, fg)
    loss_gen = generator_loss(g)
    return loss_mel, loss_kl, loss_fm, loss_gen


def _d_loss(D, w, o, amp):
    with amp.ctx():
        r, g, _, _ = D(w, o.detach())
    return discriminator_loss([x.float() for x in r], [x.float() for x in g])


def train_step(G, D, optG, optD, cfg, batch, accum=1, amp=None, state=None):
    """Un paso de entrenamiento. accum>1 divide el lote en trozos (acumulacion de gradientes) para gastar
    menos memoria: primero el discriminador con todos los trozos, luego el generador recalculando cada trozo
    con el mismo estado aleatorio (mismo resultado que el lote entero salvo redondeos y la ponderacion de KL).
    state: {"d_done": bool}; si un fallo de memoria ocurre despues de actualizar D, el reintento no lo repite."""
    amp = amp or Amp("cpu")
    state = state if state is not None else {}
    phone, pitch, pitchf, wav, lens = batch
    n = phone.shape[0]
    if accum <= 1 and amp.dtype is None:
        # Ruta original (exactamente la de la 0.6).
        o, w, y_mel, y_mask, lat = _g_forward(G, cfg, phone, pitch, pitchf, wav, lens, amp)
        if not state.get("d_done"):
            loss_disc = _d_loss(D, w, o, amp)
            optD.zero_grad()
            loss_disc.backward()
            optD.step()
            state["d_done"] = True
            state["loss_disc"] = float(loss_disc.detach())
        loss_mel, loss_kl, loss_fm, loss_gen = _g_loss(D, cfg, o, w, y_mel, y_mask, lat, amp)
        total = loss_gen + loss_fm + loss_mel + loss_kl
        optG.zero_grad()
        total.backward()
        optG.step()
        vals = [float(v.detach()) for v in (loss_mel, loss_kl, loss_fm, loss_gen)] + [state["loss_disc"]]
    else:
        k = max(1, min(int(accum), n))
        chunks = [list(range(i * n // k, (i + 1) * n // k)) for i in range(k)]
        chunks = [c for c in chunks if c]
        rngs = []
        if not state.get("d_done"):
            optD.zero_grad()
            ld = 0.0
            for c in chunks:
                rngs.append(_rng_get(wav.device))
                with torch.no_grad():
                    o, w, *_ = _g_forward(G, cfg, *(x[c] for x in batch), amp)
                loss = _d_loss(D, w, o, amp) * (len(c) / n)
                amp.backward(loss, amp.scalerD)
                ld += float(loss.detach())
            amp.step(optD, amp.scalerD)
            state["d_done"] = True
            state["loss_disc"] = ld
            state["rngs"] = rngs
        rngs = state.get("rngs") or []
        if len(rngs) != len(chunks):  # el lote se ha partido en mas trozos entre medias: los de antes ya no casan
            rngs = [None] * len(chunks)
        optG.zero_grad()
        sums = [0.0, 0.0, 0.0, 0.0]
        for c, rs in zip(chunks, rngs):
            if rs is not None:
                _rng_set(rs, wav.device)
            o, w, y_mel, y_mask, lat = _g_forward(G, cfg, *(x[c] for x in batch), amp)
            parts = _g_loss(D, cfg, o, w, y_mel, y_mask, lat, amp)
            f = len(c) / n
            amp.backward(sum(parts) * f, amp.scalerG)
            for i, v in enumerate(parts):
                sums[i] += float(v.detach()) * f
        amp.step(optG, amp.scalerG)
        vals = sums + [state["loss_disc"]]
    out = dict(zip(LOSS_KEYS, vals))
    if not all(math.isfinite(v) for v in out.values()):
        raise ValueError("El entrenamiento dio valores no válidos (NaN). Prueba con otro tamaño de lote o revisa el audio.")
    return out


def is_oom(e):
    oom = getattr(torch, "OutOfMemoryError", None) or getattr(torch.cuda, "OutOfMemoryError", None)
    if oom is not None and isinstance(e, oom):
        return True
    return isinstance(e, RuntimeError) and "out of memory" in str(e).lower()


def free_memory():
    gc.collect()
    if torch.cuda.is_available():
        torch.cuda.empty_cache()


def validate(G, data, val_ids, cfg, device, seed):
    if not val_ids:
        return None
    G.eval()
    total, frames = 0.0, 0
    with torch.random.fork_rng(devices=[]):
        torch.manual_seed(seed)
        for i in range(0, len(val_ids), 4):
            _phone, _pitch, pitchf, wav, lens = data.batch(val_ids[i : i + 4], device)
            spec = spectrogram(wav, cfg["n_fft"], cfg["hop"], cfg["win"], cfg.get("floor", NORMAL))
            sid = torch.zeros(wav.shape[0], dtype=torch.long, device=device)
            o = G.reconstruct(spec, lens, pitchf, sid)
            m_r = mel_spectrogram(wav, cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"])  # se mide siempre igual
            m_g = mel_spectrogram(o.squeeze(1), cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"])
            t = min(m_r.shape[-1], m_g.shape[-1])
            for j in range(wav.shape[0]):
                n = int(min(lens[j], t))
                total += float(torch.sum(torch.abs(m_r[j, :, :n] - m_g[j, :, :n])))
                frames += n * m_r.shape[1]
    G.train()
    return total / max(1, frames)


class Ema:
    """Media movil de los pesos. Al principio sigue de cerca al modelo y despues promedia cada vez mas pasos."""

    def __init__(self, model, decay=EMA_DECAY):
        self.decay, self.n = decay, 0
        self.shadow = {k: v.detach().clone() for k, v in model.state_dict().items()}

    @torch.no_grad()
    def update(self, model):
        self.n += 1
        d = min(self.decay, (1 + self.n) / (10 + self.n))
        for k, v in model.state_dict().items():
            if v.is_floating_point():
                self.shadow[k].lerp_(v, 1 - d)
            else:
                self.shadow[k].copy_(v)

    def state(self):
        return {"n": self.n, "shadow": self.shadow}

    def load(self, st):
        self.n = int(st["n"])
        for k, v in st["shadow"].items():
            self.shadow[k].copy_(v)


def speak(G, phone, lens, pitch, pitchf, sid, hop):
    """Lo mismo que hara una conversion: misma variacion y con la ondulacion que deshace los tonos fijos (natural.steady)."""
    sway = nat.wobble(pitchf.shape[1])
    y = G.convert(phone, lens, pitch, pitchf * (1 + torch.from_numpy(sway).to(pitchf)), sid, nat.VARIATION).squeeze(1).float().cpu().numpy()
    return np.stack([nat.steady(v, sway, hop) for v in y])


def validate_conversion(G, data, ids, cfg, device, seed):
    """Convierte de verdad los trozos reservados (contenido + tono -> voz) y mide lo lejos que quedan de la voz real
    (distancia mel L1). Menor es mejor."""
    if not ids:
        return None
    G.eval()
    total, frames = 0.0, 0
    with torch.random.fork_rng(devices=[]):
        torch.manual_seed(seed)
        for i in range(0, len(ids), 4):
            phone, pitch, pitchf, wav, lens = data.batch(ids[i : i + 4], device)
            sid = torch.zeros(wav.shape[0], dtype=torch.long, device=device)
            y = torch.from_numpy(speak(G, phone, lens, pitch, pitchf, sid, cfg["hop"])).to(wav.device)
            a = mel_spectrogram(wav, cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"])
            b = mel_spectrogram(y, cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"])
            t = min(a.shape[-1], b.shape[-1])
            for j in range(wav.shape[0]):
                n = int(min(lens[j], t))
                total += float(torch.sum(torch.abs(a[j, :, :n] - b[j, :, :n])))
                frames += n * a.shape[1]
    return total / max(1, frames)


def write_preview(G, data, ids, cfg, device, path, seed, seconds=9.0):
    """Unas frases reservadas dichas por el modelo, para oir como va. Junto a ellas, las mismas en la voz real."""
    G.eval()
    fake, real, left = [], [], seconds
    with torch.random.fork_rng(devices=[]):
        torch.manual_seed(seed)
        for pid in ids:
            phone, pitch, pitchf, wav, lens = data.batch([pid], device)
            sid = torch.zeros(1, dtype=torch.long, device=device)
            y = speak(G, phone, lens, pitch, pitchf, sid, cfg["hop"])[0]
            fake.append(y)
            real.append(wav[0].cpu().numpy())
            left -= len(y) / cfg["sr"]
            if left <= 0:
                break
    for name, parts in ((path[:-4] + "_real.wav", real), (path, fake)):
        write_wav_float(name + ".tmp", np.concatenate(parts).astype(np.float32), cfg["sr"])
        replace(name + ".tmp", name)


def run(req, on_step, on_epoch, pretrained=None):
    """Entrena. Devuelve "done" o "paused". req: run_dir, epochs, batch_size,
    save_every, seed, resume, pause_file, device, (config), y desde la 1.1:
    precision (fp32|fp16|bf16|auto), accum (trozos por lote), max_oom_retries, on_notice(msg).
    Modo natural: natural (true), auto (true: `epochs` es el maximo y para solo), patience (epocas sin mejorar que se
    esperan), min_epochs y recipe (RECIPE; solo para probar otra). Un entrenamiento a medias sigue con la suya."""
    run_dir = req["run_dir"]
    ds_dir = os.path.join(run_dir, "dataset")
    ck_dir = os.path.join(run_dir, "checkpoints")
    os.makedirs(ck_dir, exist_ok=True)
    fl = read_filelist(ds_dir)
    cfg = _cfg(req, fl["sample_rate"])
    train_ids, val_ids = list(fl["train"]), list(fl["val"])
    if not train_ids:
        raise ValueError("El dataset no tiene audio útil para entrenar.")
    device = req.get("device", "cpu")
    seed = int(req.get("seed", 1234))
    epochs = int(req["epochs"])
    save_every = max(1, int(req.get("save_every", 5)))
    batch = max(1, min(int(req.get("batch_size", 4)), len(train_ids)))
    pause_file = req.get("pause_file") or ""
    amp = Amp(device, req.get("precision", "fp32"))
    accum = max(1, int(req.get("accum", 1)))
    max_retries = max(0, int(req.get("max_oom_retries", 3)))
    notice = req.get("on_notice") or (lambda msg: None)
    natural = bool(req.get("natural", False))
    auto = natural and bool(req.get("auto", False))
    judge_ids = val_ids or train_ids[:: max(1, len(train_ids) // 4)][:4]  # sin voz reservada, unos trozos de muestra

    torch.manual_seed(seed)  # mismos pesos iniciales si no hay preentrenados
    G = TrainSynth(cfg["model"], cfg["segment"] // cfg["hop"]).to(device)
    D = MultiPeriodDiscriminator().to(device)
    optG = torch.optim.AdamW(G.parameters(), LR, betas=BETAS, eps=EPS)
    optD = torch.optim.AdamW(D.parameters(), LR, betas=BETAS, eps=EPS)
    schG = torch.optim.lr_scheduler.ExponentialLR(optG, gamma=LR_DECAY)
    schD = torch.optim.lr_scheduler.ExponentialLR(optD, gamma=LR_DECAY)
    st = {"epoch": 1, "step": 0, "global_step": 0, "history": [], "sums": {}, "count": 0, "elapsed": 0.0,
          "start": 0.0, "best": 0.0, "best_epoch": 0, "stopped": False}
    ck_path, best_path = os.path.join(ck_dir, CKPT), os.path.join(ck_dir, BEST)
    ema, recipe = None, dict(RECIPE if natural else BEFORE, **(req.get("recipe") or {}))
    if req.get("resume") and os.path.isfile(ck_path):
        ck = torch.load(ck_path, map_location="cpu", weights_only=True)
        if ck.get("batch_size") != batch or ck.get("sample_rate") != fl["sample_rate"] or ck.get("n_train") != len(train_ids):
            raise ValueError("El punto de control no corresponde a este dataset o tamaño de lote. Empieza de nuevo.")
        G.load_state_dict(ck["G"])
        D.load_state_dict(ck["D"])
        optG.load_state_dict(ck["optG"])
        optD.load_state_dict(ck["optD"])
        schG.load_state_dict(ck["schG"])
        schD.load_state_dict(ck["schD"])
        recipe = dict(BEFORE, **(ck.get("recipe") or {}))
        for k in st:
            st[k] = ck["state"].get(k, st[k])
        torch.set_rng_state(ck["rng"])
        # Desde la 1.1: trozos por lote tras un fallo de memoria y estado de la precision mixta.
        accum = max(accum, int(ck["state"].get("accum", 1)))
        amp.load(ck.get("amp"))
        if natural:
            ema = Ema(G)
            if ck.get("ema"):
                ema.load(ck["ema"])
    else:
        if pretrained:
            G.load_state_dict(pretrained["G"], strict=True)
            D.load_state_dict(pretrained["D"], strict=True)
        if natural:
            ema = Ema(G)
        for old in (best_path, os.path.join(ck_dir, PREVIEW), os.path.join(ck_dir, PREVIEW[:-4] + "_real.wav")):
            if os.path.isfile(old):
                os.remove(old)
        torch.manual_seed(seed)
    data, judge = Data(ds_dir, cfg["hop"], recipe["line"]), None
    cfg, G.dec.clean = dict(cfg, floor=FINE if recipe["fine"] else NORMAL), recipe["clean"]
    if natural:
        with torch.random.fork_rng(devices=[]):
            judge = TrainSynth(cfg["model"], cfg["segment"] // cfg["hop"]).to(device)
        judge.dec.clean = recipe["clean"]
        if not st["start"]:  # de donde se parte: sirve para decir cuanto ha aprendido
            judge.load_state_dict(ema.shadow)
            st["start"] = validate_conversion(judge, data, judge_ids, cfg, device, seed)
    G.train()
    D.train()

    def save():
        st["accum"] = accum
        _save(ck_path, {"amp": amp.state(), "precision": amp.name,
            "G": G.state_dict(), "D": D.state_dict(), "optG": optG.state_dict(), "optD": optD.state_dict(),
            "schG": schG.state_dict(), "schD": schD.state_dict(), "rng": torch.get_rng_state(), "state": st,
            "batch_size": batch, "sample_rate": fl["sample_rate"], "n_train": len(train_ids), "config": cfg["model"],
            "ema": ema.state() if ema else None, "recipe": recipe,
        })

    told = []

    def busy(e):
        """Otro programa tiene cogido un archivo: por eso no se para un entrenamiento de horas. Se guarda en la vuelta que viene."""
        if not told:
            told.append(1)
            notice("%s Mientras tanto se sigue entrenando, y se vuelve a intentar en la próxima vuelta." % e)

    def judge_epoch(epoch, entry):
        """Nota de la epoca con la media movil; si es la mejor hasta ahora, se guarda aparte y se deja una muestra."""
        judge.load_state_dict(ema.shadow)
        score = validate_conversion(judge, data, judge_ids, cfg, device, seed)
        entry["val_conv"] = round(score, 5)
        better = not st["best_epoch"] or score < st["best"] * (1 - MIN_GAIN)
        if better:
            try:
                _save(best_path, {"G": {k: v.half() if v.is_floating_point() else v for k, v in judge.state_dict().items()
                                        if not k.startswith("enc_q.")},
                                  "config": cfg["model"], "sample_rate": fl["sample_rate"], "epoch": epoch, "score": score, "recipe": recipe,
                                  "step": st["global_step"]})
                st["best"], st["best_epoch"] = score, epoch
                write_preview(judge, data, judge_ids, cfg, device, os.path.join(ck_dir, PREVIEW), seed)
            except PermissionError as e:
                better = st["best_epoch"] == epoch
                busy(e)
        entry["best"], entry["best_epoch"], entry["val_start"] = better, st["best_epoch"], round(st["start"], 5)

    steps = math.ceil(len(train_ids) / batch)
    # Para solo cuando lleva sin mejorar un tercio de lo entrenado, y nunca antes de unos 800 pasos (de 10 a 40 epocas).
    floor_epochs = int(req.get("min_epochs", 0)) or max(10, min(40, math.ceil(800 / steps)))
    avg_step, avg_val = None, 0.0
    if auto and st["stopped"]:
        return "done"
    while st["epoch"] <= epochs:
        epoch = st["epoch"]
        order = np.random.RandomState(seed + epoch).permutation(len(train_ids))
        batches = [order[i : i + batch] for i in range(0, len(order), batch)]
        for bi in range(st["step"], len(batches)):
            t0 = time.time()
            ids = [train_ids[k] for k in batches[bi]]
            step_state, retries = {}, 0
            while True:
                try:
                    losses = train_step(G, D, optG, optD, cfg, data.batch(ids, device), accum, amp, step_state)
                    break
                except Exception as e:  # noqa: BLE001 - solo se recupera de falta de memoria
                    if not is_oom(e):
                        raise
                    free_memory()
                    if retries >= max_retries or accum >= len(ids):
                        raise MemoryError(
                            "Sin memoria en la %s incluso dividiendo el lote en %d trozos. El último punto de control "
                            "guardado no se ha tocado. Prueba con un lote menor (empezando de cero) o con la CPU."
                            % ("GPU" if amp.device_type == "cuda" else "memoria", accum)) from None
                    retries += 1
                    accum = min(len(ids), accum * 2)
                    notice("Memoria insuficiente: el lote se procesa ahora en %d trozos (mismo tamaño de lote). "
                           "Reintento %d de %d." % (accum, retries, max_retries))
            if ema:
                ema.update(G)
            dt = time.time() - t0
            avg_step = dt if avg_step is None else 0.9 * avg_step + 0.1 * dt
            st["global_step"] += 1
            st["step"] = bi + 1
            st["count"] += 1
            st["elapsed"] += dt
            for k, v in losses.items():
                st["sums"][k] = st["sums"].get(k, 0.0) + v
            if natural:
                left = (epochs - epoch) * steps + steps - (bi + 1)
                losses = dict(losses, eta=left * avg_step + (epochs - epoch + 1) * avg_val)
            on_step(epoch, epochs, bi + 1, steps, st["global_step"], losses, avg_step)
            if pause_file and os.path.exists(pause_file):
                try:
                    save()
                except PermissionError as e:  # el archivo de pausa sigue ahi: se vuelve a intentar en el paso siguiente
                    busy(e)
                    continue
                try:
                    os.remove(pause_file)
                except OSError:
                    pass
                return "paused"
        t0 = time.time()
        val = validate(G, data, val_ids, cfg, device, seed)
        schG.step()
        schD.step()
        entry = {"epoch": epoch, "seconds": round(st["elapsed"], 2), "lr": schG.get_last_lr()[0],
                 "val_mel": None if val is None else round(val, 5)}
        for k in LOSS_KEYS:
            entry[k] = round(st["sums"].get(k, 0.0) / max(1, st["count"]), 5)
        if natural:
            judge_epoch(epoch, entry)
        dt = time.time() - t0
        avg_val = dt if avg_val == 0.0 else 0.8 * avg_val + 0.2 * dt
        st["history"].append(entry)
        st.update(epoch=epoch + 1, step=0, sums={}, count=0, elapsed=0.0)
        if auto and epoch < epochs:
            wait = int(req.get("patience", 0)) or max(12, epoch // 3)
            if epoch >= floor_epochs and epoch - st["best_epoch"] >= wait:
                st["stopped"] = entry["stopped"] = True
        on_epoch(entry)
        last, kept = epoch == epochs or st["stopped"], False
        if epoch % save_every == 0 or last:
            try:
                save()
                kept = True
            except PermissionError as e:
                if last:
                    raise
                busy(e)
        if st["stopped"]:
            break
        if pause_file and os.path.exists(pause_file):
            try:
                if not kept:
                    save()
            except PermissionError as e:
                busy(e)
                continue
            try:
                os.remove(pause_file)
            except OSError:
                pass
            return "paused"
    return "done"


def load_best(run_dir):
    """La mejor copia guardada por el modo natural, o None si no hay."""
    p = os.path.join(run_dir, "checkpoints", BEST)
    return torch.load(p, map_location="cpu", weights_only=True) if os.path.isfile(p) else None


def load_checkpoint_weights(run_dir):
    ck = torch.load(os.path.join(run_dir, "checkpoints", CKPT), map_location="cpu", weights_only=True)
    return ck
