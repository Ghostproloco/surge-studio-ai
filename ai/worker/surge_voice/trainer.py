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
"""
import contextlib
import gc
import math
import os
import time

import numpy as np
import torch
import torch.nn.functional as F

from .audio_io import read_wav
from .dataset import read_filelist
from .mel import mel_from_spec, mel_spectrogram, spectrogram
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


class Data:
    def __init__(self, ds_dir, hop):
        self.dir, self.hop = ds_dir, hop

    def item(self, pid):
        wav, _ = read_wav(os.path.join(self.dir, "0_gt", pid + ".wav"))
        wav = wav[:, 0]
        feat = np.repeat(np.load(os.path.join(self.dir, "3_feature768", pid + ".npy"), allow_pickle=False), 2, axis=0)
        pitch = np.load(os.path.join(self.dir, "2a_f0", pid + ".npy"), allow_pickle=False)
        pitchf = np.load(os.path.join(self.dir, "2b_f0nsf", pid + ".npy"), allow_pickle=False)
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
    os.replace(tmp, path)


class Amp:
    """Precision mixta. dtype None = fp32 (sin cambios). En CUDA, fp16 usa GradScaler; bf16 no lo necesita.
    En CPU se admite bf16 (sirve para probar esta ruta sin GPU)."""

    def __init__(self, device, precision="fp32"):
        self.device_type = "cuda" if str(device).startswith("cuda") else "cpu"
        self.dtype = None
        if precision == "auto":
            if self.device_type == "cuda":
                precision = "bf16" if torch.cuda.is_bf16_supported() else "fp16"
            else:
                precision = "fp32"
        if precision == "fp16":
            if self.device_type != "cuda":
                raise ValueError("La precision fp16 solo se admite en GPU.")
            self.dtype = torch.float16
        elif precision == "bf16":
            self.dtype = torch.bfloat16
        elif precision != "fp32":
            raise ValueError("Precision no admitida: %s" % precision)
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
    seg = cfg["segment"] // cfg["hop"]
    sid = torch.zeros(phone.shape[0], dtype=torch.long, device=phone.device)
    spec = spectrogram(wav, cfg["n_fft"], cfg["hop"], cfg["win"])
    with amp.ctx():
        o, ids, y_mask, (_z, z_p, m_p, logs_p, _m_q, logs_q) = G(phone, lens, pitch, pitchf, spec, lens, sid)
    o = o.float()
    mel = mel_from_spec(spec, cfg["sr"], cfg["n_fft"], cfg["n_mels"])
    y_mel = slice_frames(mel, ids, seg)
    w = slice_frames(wav.unsqueeze(1), ids * cfg["hop"], cfg["segment"])
    return o, w, y_mel, y_mask, (z_p.float(), m_p.float(), logs_p.float(), logs_q.float())


def _g_loss(D, cfg, o, w, y_mel, y_mask, lat, amp):
    z_p, m_p, logs_p, logs_q = lat
    y_hat_mel = mel_spectrogram(o.squeeze(1), cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"])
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
        rngs = state.get("rngs") or [None] * len(chunks)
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
        raise ValueError("El entrenamiento dio valores no validos (NaN). Prueba con otro tamano de lote o revisa el audio.")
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
            spec = spectrogram(wav, cfg["n_fft"], cfg["hop"], cfg["win"])
            sid = torch.zeros(wav.shape[0], dtype=torch.long, device=device)
            o = G.reconstruct(spec, lens, pitchf, sid)
            m_r = mel_from_spec(spec, cfg["sr"], cfg["n_fft"], cfg["n_mels"])
            m_g = mel_spectrogram(o.squeeze(1), cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"])
            t = min(m_r.shape[-1], m_g.shape[-1])
            for j in range(wav.shape[0]):
                n = int(min(lens[j], t))
                total += float(torch.sum(torch.abs(m_r[j, :, :n] - m_g[j, :, :n])))
                frames += n * m_r.shape[1]
    G.train()
    return total / max(1, frames)


def run(req, on_step, on_epoch, pretrained=None):
    """Entrena. Devuelve "done" o "paused". req: run_dir, epochs, batch_size,
    save_every, seed, resume, pause_file, device, (config), y desde la 1.1:
    precision (fp32|fp16|bf16|auto), accum (trozos por lote), max_oom_retries, on_notice(msg)."""
    run_dir = req["run_dir"]
    ds_dir = os.path.join(run_dir, "dataset")
    ck_dir = os.path.join(run_dir, "checkpoints")
    os.makedirs(ck_dir, exist_ok=True)
    fl = read_filelist(ds_dir)
    cfg = _cfg(req, fl["sample_rate"])
    train_ids, val_ids = list(fl["train"]), list(fl["val"])
    if not train_ids:
        raise ValueError("El dataset no tiene audio util para entrenar.")
    device = req.get("device", "cpu")
    seed = int(req.get("seed", 1234))
    epochs = int(req["epochs"])
    save_every = max(1, int(req.get("save_every", 5)))
    batch = max(1, min(int(req.get("batch_size", 4)), len(train_ids)))
    pause_file = req.get("pause_file") or ""
    data = Data(ds_dir, cfg["hop"])
    amp = Amp(device, req.get("precision", "fp32"))
    accum = max(1, int(req.get("accum", 1)))
    max_retries = max(0, int(req.get("max_oom_retries", 3)))
    notice = req.get("on_notice") or (lambda msg: None)

    torch.manual_seed(seed)  # mismos pesos iniciales si no hay preentrenados
    G = TrainSynth(cfg["model"], cfg["segment"] // cfg["hop"]).to(device)
    D = MultiPeriodDiscriminator().to(device)
    optG = torch.optim.AdamW(G.parameters(), LR, betas=BETAS, eps=EPS)
    optD = torch.optim.AdamW(D.parameters(), LR, betas=BETAS, eps=EPS)
    schG = torch.optim.lr_scheduler.ExponentialLR(optG, gamma=LR_DECAY)
    schD = torch.optim.lr_scheduler.ExponentialLR(optD, gamma=LR_DECAY)
    st = {"epoch": 1, "step": 0, "global_step": 0, "history": [], "sums": {}, "count": 0, "elapsed": 0.0}
    st_keys = tuple(st)
    ck_path = os.path.join(ck_dir, CKPT)
    if req.get("resume") and os.path.isfile(ck_path):
        ck = torch.load(ck_path, map_location="cpu", weights_only=True)
        if ck.get("batch_size") != batch or ck.get("sample_rate") != fl["sample_rate"] or ck.get("n_train") != len(train_ids):
            raise ValueError("El punto de control no corresponde a este dataset o tamano de lote. Empieza de nuevo.")
        G.load_state_dict(ck["G"])
        D.load_state_dict(ck["D"])
        optG.load_state_dict(ck["optG"])
        optD.load_state_dict(ck["optD"])
        schG.load_state_dict(ck["schG"])
        schD.load_state_dict(ck["schD"])
        for k in st_keys:
            st[k] = ck["state"][k]
        torch.set_rng_state(ck["rng"])
        # Desde la 1.1: trozos por lote tras un fallo de memoria y estado de la precision mixta.
        accum = max(accum, int(ck["state"].get("accum", 1)))
        amp.load(ck.get("amp"))
    else:
        if pretrained:
            G.load_state_dict(pretrained["G"], strict=True)
            D.load_state_dict(pretrained["D"], strict=True)
        torch.manual_seed(seed)
    G.train()
    D.train()

    def save():
        st["accum"] = accum
        _save(ck_path, {"amp": amp.state(), "precision": amp.name,
            "G": G.state_dict(), "D": D.state_dict(), "optG": optG.state_dict(), "optD": optD.state_dict(),
            "schG": schG.state_dict(), "schD": schD.state_dict(), "rng": torch.get_rng_state(), "state": st,
            "batch_size": batch, "sample_rate": fl["sample_rate"], "n_train": len(train_ids), "config": cfg["model"],
        })

    steps = math.ceil(len(train_ids) / batch)
    avg_step = None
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
                            "Sin memoria en la %s incluso dividiendo el lote en %d trozos. El ultimo punto de control "
                            "guardado no se ha tocado. Prueba con un lote menor (empezando de cero) o con la CPU."
                            % ("GPU" if amp.device_type == "cuda" else "memoria", accum)) from None
                    retries += 1
                    accum = min(len(ids), accum * 2)
                    notice("Memoria insuficiente: el lote se procesa ahora en %d trozos (mismo tamano de lote). "
                           "Reintento %d de %d." % (accum, retries, max_retries))
            dt = time.time() - t0
            avg_step = dt if avg_step is None else 0.9 * avg_step + 0.1 * dt
            st["global_step"] += 1
            st["step"] = bi + 1
            st["count"] += 1
            st["elapsed"] += dt
            for k, v in losses.items():
                st["sums"][k] = st["sums"].get(k, 0.0) + v
            on_step(epoch, epochs, bi + 1, steps, st["global_step"], losses, avg_step)
            if pause_file and os.path.exists(pause_file):
                save()
                try:
                    os.remove(pause_file)
                except OSError:
                    pass
                return "paused"
        val = validate(G, data, val_ids, cfg, device, seed)
        schG.step()
        schD.step()
        entry = {"epoch": epoch, "seconds": round(st["elapsed"], 2), "lr": schG.get_last_lr()[0],
                 "val_mel": None if val is None else round(val, 5)}
        for k in LOSS_KEYS:
            entry[k] = round(st["sums"].get(k, 0.0) / max(1, st["count"]), 5)
        st["history"].append(entry)
        st.update(epoch=epoch + 1, step=0, sums={}, count=0, elapsed=0.0)
        on_epoch(entry)
        if epoch % save_every == 0 or epoch == epochs:
            save()
        if pause_file and os.path.exists(pause_file):
            if not (epoch % save_every == 0 or epoch == epochs):
                save()
            try:
                os.remove(pause_file)
            except OSError:
                pass
            return "paused"
    return "done"


def load_checkpoint_weights(run_dir):
    ck = torch.load(os.path.join(run_dir, "checkpoints", CKPT), map_location="cpu", weights_only=True)
    return ck
