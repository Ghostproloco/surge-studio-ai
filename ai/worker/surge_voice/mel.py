"""Espectrogramas para entrenar (mismas definiciones que RVC/VITS).

- spectrogram(): modulo de la STFT sin centrar, con relleno reflejado de
  (n_fft - hop) / 2 a cada lado: una trama por cada `hop` muestras.
- mel_filterbank(): banco mel triangular con escala y normalizacion de
  area "slaney" (por defecto de librosa) o escala HTK.
- mel_from_spec(): log(max(mel, suelo)).
El suelo es el de RVC de 2023 (NORMAL). Con FINE, el de RVC de julio de 2026,
tambien cuenta el detalle flojo de los agudos: solo se usa al entrenar, para
que las demas medidas se puedan seguir comparando con las de siempre.
"""
import numpy as np
import torch
import torch.nn.functional as F


def _hz_to_mel(f, htk):
    f = np.asanyarray(f, dtype=np.float64)
    if htk:
        return 2595.0 * np.log10(1.0 + f / 700.0)
    f_sp = 200.0 / 3
    mels = f / f_sp
    min_log_hz = 1000.0
    min_log_mel = min_log_hz / f_sp
    logstep = np.log(6.4) / 27.0
    return np.where(f >= min_log_hz, min_log_mel + np.log(np.maximum(f, 1e-10) / min_log_hz) / logstep, mels)


def _mel_to_hz(m, htk):
    m = np.asanyarray(m, dtype=np.float64)
    if htk:
        return 700.0 * (10.0 ** (m / 2595.0) - 1.0)
    f_sp = 200.0 / 3
    freqs = f_sp * m
    min_log_hz = 1000.0
    min_log_mel = min_log_hz / f_sp
    logstep = np.log(6.4) / 27.0
    return np.where(m >= min_log_mel, min_log_hz * np.exp(logstep * (m - min_log_mel)), freqs)


def mel_filterbank(sr, n_fft, n_mels, fmin=0.0, fmax=None, htk=False):
    fmax = sr / 2.0 if fmax is None else fmax
    fft_freqs = np.linspace(0, sr / 2.0, 1 + n_fft // 2)
    mel_f = _mel_to_hz(np.linspace(_hz_to_mel(fmin, htk), _hz_to_mel(fmax, htk), n_mels + 2), htk)
    fdiff = np.diff(mel_f)
    ramps = mel_f[:, None] - fft_freqs[None, :]
    w = np.zeros((n_mels, 1 + n_fft // 2), dtype=np.float64)
    for i in range(n_mels):
        lower = -ramps[i] / fdiff[i]
        upper = ramps[i + 2] / fdiff[i + 1]
        w[i] = np.maximum(0.0, np.minimum(lower, upper))
    enorm = 2.0 / (mel_f[2 : n_mels + 2] - mel_f[:n_mels])
    w *= enorm[:, None]
    return w.astype(np.float32)


NORMAL, FINE = (1e-6, 1e-5), (2e-7, 2e-6)  # (lo que se suma dentro de la raiz, mel mas flojo que cuenta)
_CACHE = {}


def _window(win, device):
    key = ("win", win, str(device))
    if key not in _CACHE:
        _CACHE[key] = torch.hann_window(win).to(device)
    return _CACHE[key]


def _basis(sr, n_fft, n_mels, fmin, fmax, device):
    key = ("mel", sr, n_fft, n_mels, fmin, fmax, str(device))
    if key not in _CACHE:
        _CACHE[key] = torch.from_numpy(mel_filterbank(sr, n_fft, n_mels, fmin, fmax)).to(device)
    return _CACHE[key]


def spectrogram(y, n_fft, hop, win, floor=NORMAL):
    """y: [B, N] -> [B, n_fft/2+1, N/hop]"""
    p = int((n_fft - hop) / 2)
    y = F.pad(y.unsqueeze(1), (p, p), mode="reflect").squeeze(1)
    spec = torch.stft(y, n_fft, hop_length=hop, win_length=win, window=_window(win, y.device), center=False,
                      normalized=False, onesided=True, return_complex=True)
    return torch.sqrt(spec.real.pow(2) + spec.imag.pow(2) + floor[0])


def mel_from_spec(spec, sr, n_fft, n_mels, fmin=0.0, fmax=None, floor=NORMAL):
    basis = _basis(sr, n_fft, n_mels, fmin, fmax, spec.device)
    return torch.log(torch.clamp(torch.matmul(basis, spec), min=floor[1]))


def mel_spectrogram(y, sr, n_fft, n_mels, hop, win, fmin=0.0, fmax=None, floor=NORMAL):
    return mel_from_spec(spectrogram(y, n_fft, hop, win, floor), sr, n_fft, n_mels, fmin, fmax, floor)
