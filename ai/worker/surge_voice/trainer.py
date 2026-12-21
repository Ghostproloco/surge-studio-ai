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


def train_step(G, D, optG, optD, cfg, batch):
    phone, pitch, pitchf, wav, lens = batch
    seg = cfg["segment"] // cfg["hop"]
    sid = torch.zeros(phone.shape[0], dtype=torch.long, device=phone.device)
    spec = spectrogram(wav, cfg["n_fft"], cfg["hop"], cfg["win"])
    o, ids, y_mask, (_z, z_p, m_p, logs_p, _m_q, logs_q) = G(phone, lens, pitch, pitchf, spec, lens, sid)
    mel = mel_from_spec(spec, cfg["sr"], cfg["n_fft"], cfg["n_mels"])
    y_mel = slice_frames(mel, ids, seg)
    y_hat_mel = mel_spectrogram(o.squeeze(1), cfg["sr"], cfg["n_fft"], cfg["n_mels"], cfg["hop"], cfg["win"])
    w = slice_frames(wav.unsqueeze(1), ids * cfg["hop"], cfg["segment"])
    r, g, _, _ = D(w, o.detach())
    loss_disc = discriminator_loss(r, g)
    optD.zero_grad()
    loss_disc.backward()
    optD.step()
    r, g, fr, fg = D(w, o)
    loss_mel = F.l1_loss(y_mel, y_hat_mel) * C_MEL
    loss_kl = kl_loss(z_p, logs_q, m_p, logs_p, y_mask) * C_KL
    loss_fm = feature_loss(fr, fg)
    loss_gen = generator_loss(g)
    total = loss_gen + loss_fm + loss_mel + loss_kl
    optG.zero_grad()
    total.backward()
    optG.step()
    vals = (loss_mel, loss_kl, loss_fm, loss_gen, loss_disc)
    out = {k: float(v.detach()) for k, v in zip(LOSS_KEYS, vals)}
    if not all(math.isfinite(v) for v in out.values()):
        raise ValueError("El entrenamiento dio valores no validos (NaN). Prueba con otro tamano de lote o revisa el audio.")
    return out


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
    save_every, seed, resume, pause_file, device, (config)."""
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

    torch.manual_seed(seed)  # mismos pesos iniciales si no hay preentrenados
    G = TrainSynth(cfg["model"], cfg["segment"] // cfg["hop"]).to(device)
    D = MultiPeriodDiscriminator().to(device)
    optG = torch.optim.AdamW(G.parameters(), LR, betas=BETAS, eps=EPS)
    optD = torch.optim.AdamW(D.parameters(), LR, betas=BETAS, eps=EPS)
    schG = torch.optim.lr_scheduler.ExponentialLR(optG, gamma=LR_DECAY)
    schD = torch.optim.lr_scheduler.ExponentialLR(optD, gamma=LR_DECAY)
    st = {"epoch": 1, "step": 0, "global_step": 0, "history": [], "sums": {}, "count": 0, "elapsed": 0.0}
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
        for k in st:
            st[k] = ck["state"][k]
        torch.set_rng_state(ck["rng"])
    else:
        if pretrained:
            G.load_state_dict(pretrained["G"], strict=True)
            D.load_state_dict(pretrained["D"], strict=True)
        torch.manual_seed(seed)
    G.train()
    D.train()

    def save():
        _save(ck_path, {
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
            losses = train_step(G, D, optG, optD, cfg, data.batch([train_ids[k] for k in batches[bi]], device))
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
