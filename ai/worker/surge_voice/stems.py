"""Separacion de pistas (stems) con HTDemucs, en local (RICJURAM STUDIOS).

El modelo oficial de Meta (htdemucs, 4 fuentes: bateria, bajo, otros y voz) se
baja una vez desde dl.fbaipublicfiles.com con huella SHA-256 fijada y se carga
sin ejecutar nada del archivo (safe_load.load_pinned_demucs). El audio nunca
sale del ordenador.
"""
import math
from fractions import Fraction

import numpy as np

MODELS = {
    "htdemucs": {
        "url": "https://dl.fbaipublicfiles.com/demucs/hybrid_transformer/955717e8-8726e21a.th",
        "file": "htdemucs_955717e8-8726e21a.th",
        "sha256": "8726e21a993978c7ba086d3872e7608d7d5bfca646ca4aca459ffda844faa8b4",
        "size": 84141911,
    },
}
_ALLOWED = {("demucs.htdemucs", "HTDemucs")}
STEM_NAMES = {"drums": "Bateria", "bass": "Bajo", "other": "Otros", "vocals": "Voz"}


def build_model(key, args, kwargs, state):
    from surge_voice.demucs.htdemucs import HTDemucs

    if key != ("demucs.htdemucs", "HTDemucs"):
        raise ValueError("Modelo no admitido")
    model = HTDemucs(*args, **kwargs)
    missing, unexpected = model.load_state_dict(state, strict=False)
    if missing or unexpected:
        raise ValueError("Los pesos no encajan con el modelo (%d que faltan, %d de mas)." % (len(missing), len(unexpected)))
    model.eval()
    return model


def load_model(path, sha256):
    from surge_voice.safe_load import load_pinned_demucs

    return build_model(*load_pinned_demucs(path, sha256, _ALLOWED))


def resample(x, sr_in, sr_out):
    """x: [canales, muestras]."""
    if sr_in == sr_out:
        return x.astype(np.float32, copy=False)
    from scipy.signal import resample_poly

    g = math.gcd(int(sr_in), int(sr_out))
    return resample_poly(x, sr_out // g, sr_in // g, axis=-1).astype(np.float32)


def apply_model(model, mix, device="cpu", overlap=0.25, progress=None):
    """Separa 'mix' ([2, T] a la frecuencia del modelo, ya normalizado) por tramos
    solapados con fundido triangular, como demucs.apply.apply_model (split=True,
    shifts=0). Devuelve [fuentes, 2, T]."""
    import torch

    seg = model.segment
    seg = Fraction(seg) if not isinstance(seg, Fraction) else seg
    L = int(seg * model.samplerate)
    T = mix.shape[-1]
    stride = int((1 - overlap) * L)
    w = torch.cat([torch.arange(1, L // 2 + 1), torch.arange(L - L // 2, 0, -1)]).float()
    w = w / w.max()
    S = len(model.sources)
    out = torch.zeros(S, mix.shape[0], T)
    acc = torch.zeros(T)
    x = torch.from_numpy(np.ascontiguousarray(mix)).float()
    offsets = list(range(0, T, stride))
    model.to(device)
    with torch.no_grad():
        for i, off in enumerate(offsets):
            n = min(L, T - off)
            # Tramo centrado en una ventana de L muestras con audio real alrededor (o ceros).
            d = L - n
            a, b = off - d // 2, off + n + (d - d // 2)
            ca, cb = max(0, a), min(T, b)
            chunk = torch.zeros(x.shape[0], L)
            chunk[:, ca - a: ca - a + (cb - ca)] = x[:, ca:cb]
            y = model(chunk[None].to(device))[0].cpu()  # [S, C, L]
            y = y[..., d // 2: d // 2 + n]
            out[..., off:off + n] += w[:n] * y
            acc[off:off + n] += w[:n]
            if progress:
                progress((i + 1) / len(offsets))
    return (out / acc.clamp_min(1e-8)).numpy()


def separate(model, wav, sr, device="cpu", progress=None):
    """wav: [canales, T] a 'sr'. Devuelve {fuente: [canales, T] a 'sr'}."""
    ch = wav.shape[0]
    x = wav if ch == 2 else np.repeat(wav[:1], 2, axis=0)
    x = resample(x, sr, model.samplerate)
    ref = x.mean(0)
    mean, std = float(ref.mean()), float(ref.std()) + 1e-8
    y = apply_model(model, (x - mean) / std, device=device, progress=progress)
    y = y * std + mean
    res = {}
    T = wav.shape[-1]
    for k, name in enumerate(model.sources):
        s = resample(y[k], model.samplerate, sr)
        if s.shape[-1] < T:
            s = np.pad(s, ((0, 0), (0, T - s.shape[-1])))
        s = s[:, :T]
        res[name] = s.mean(0, keepdims=True) if ch == 1 else s
    return res
