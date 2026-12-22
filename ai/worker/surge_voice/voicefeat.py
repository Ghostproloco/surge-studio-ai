"""Rasgos de la voz sacados de la propia senal (numpy y scipy, sin modelos).

- pitch_track(): tono de cada trama por autocorrelacion normalizada (P. Boersma,
  1993) y camino optimo entre candidatos, para que no salte de octava.
- second_voice(): quita la voz principal con un peine ajustado a su tono (A. de
  Cheveigne, 1993) y mira si en lo que queda hay otro tono seguido: dos personas
  a la vez o coros.
- cepstra(): forma del espectro (coeficientes cepstrales mel) para agrupar las
  frases que suenan a la misma persona.

No hay aqui ninguna huella de voz: son medidas de tono y de timbre medio, que
sirven para separar frases de una misma sesion pero no para identificar a nadie.
"""
import numpy as np
import scipy.fft as sfft
from scipy import ndimage

SR = 16000
HOP = 160          # 10 ms
WIN = 800          # 50 ms: dos periodos y medio de la voz mas grave que se busca
F0_MIN, F0_MAX = 60.0, 1000.0
CANDS = 6
VOICED = 0.45      # autocorrelacion minima para dar una trama por sonora
OCTAVE_COST, JUMP_COST, VUV_COST = 0.02, 0.35, 0.14


def frames(x, win=WIN, hop=HOP):
    """[tramas, win], centradas en multiplos de 'hop' (una por cada 10 ms)."""
    p = win // 2
    xp = np.pad(np.asarray(x, np.float32), (p, p + hop))
    n = len(x) // hop + 1
    return np.lib.stride_tricks.sliding_window_view(xp, win)[::hop][:n]


def _autocorr(fr, win):
    n = sfft.next_fast_len(2 * len(win))
    m = fr - fr.mean(axis=1, keepdims=True)
    r = sfft.irfft(np.abs(sfft.rfft(m * win, n, axis=1)) ** 2, n, axis=1)
    rw = sfft.irfft(np.abs(sfft.rfft(win, n)) ** 2, n)
    lag = int(SR / F0_MIN) + 2
    r0 = r[:, :1].copy()
    # Suelo en la energia: en silencio digital la division daria cualquier cosa.
    r = r[:, : lag + 1] / (np.maximum(r0, 1e-7 * len(win)) * (rw[: lag + 1] / rw[0]))
    return r, r0[:, 0] / rw[0]


def _viterbi(freq, strength, silent):
    """Camino de menor coste entre candidatos. freq 0 = trama sorda."""
    t, k = freq.shape
    lf = np.log2(np.maximum(freq, 1.0))
    v = freq > 0
    back = np.zeros((t, k), np.int16)
    cost = -strength[0]
    for i in range(1, t):
        d = np.abs(lf[i][:, None] - lf[i - 1][None, :]) * JUMP_COST
        both = v[i][:, None] & v[i - 1][None, :]
        change = v[i][:, None] != v[i - 1][None, :]
        tot = cost[None, :] + np.where(both, d, np.where(change, VUV_COST, 0.0))
        b = np.argmin(tot, axis=1)
        back[i] = b
        cost = tot[np.arange(k), b] - strength[i]
    path = np.zeros(t, np.int64)
    path[-1] = int(np.argmin(cost))
    for i in range(t - 1, 0, -1):
        path[i - 1] = back[i, path[i]]
    idx = np.arange(t)
    return freq[idx, path], strength[idx, path]


def pitch_track(x, floor=1e-4):
    """x: voz a 16 kHz. Devuelve (f0 en Hz con 0 = sorda, fuerza 0..1, energia media) por trama de 10 ms."""
    win = np.hanning(WIN).astype(np.float32)
    f0, st, en = [], [], []
    for a in range(0, max(1, len(x) // HOP + 1), 3000):  # medio minuto cada vez: memoria acotada
        lo = max(0, a - 20)
        seg = x[lo * HOP : (a + 3020) * HOP]
        fr = frames(seg)
        r, p = _autocorr(fr, win)
        n = min(len(fr), 3000 + (a - lo) + 20)
        r, p = r[:n], p[:n]
        lags = np.arange(r.shape[1])
        lo_lag, hi_lag = int(SR / F0_MAX), int(SR / F0_MIN)
        c = r[:, 1:-1]
        peak = (c > r[:, :-2]) & (c >= r[:, 2:])
        peak[:, : lo_lag - 1] = False
        peak[:, hi_lag:] = False
        # A igualdad, el tono mas agudo (el periodo mas corto): el doble periodo siempre tiene un pico igual.
        score = np.where(peak, c - OCTAVE_COST * np.log2(np.maximum(lags[1:-1], 1) / lo_lag), -1.0)
        k = CANDS - 1
        top = np.argpartition(-score, k, axis=1)[:, :k]
        i = np.arange(len(r))[:, None]
        l = top + 1
        y0, y1, y2 = r[i, l - 1], r[i, l], r[i, l + 1]
        den = y0 - 2 * y1 + y2
        off = np.where(np.abs(den) > 1e-9, 0.5 * (y0 - y2) / np.where(np.abs(den) > 1e-9, den, 1.0), 0.0)
        s = score[i, top]
        good = s > 0
        freq = np.where(good, SR / np.maximum(l + np.clip(off, -0.5, 0.5), 1.0), 0.0)
        s = np.where(good, np.minimum(s, 1.0), -1.0)
        quiet = p < floor * floor
        s = np.where(quiet[:, None], -1.0, s)
        freq = np.concatenate([np.zeros((len(r), 1)), freq], axis=1)
        s = np.concatenate([np.full((len(r), 1), VOICED), s], axis=1)
        f, q = _viterbi(freq, s, quiet)
        cut = slice(a - lo, a - lo + 3000)
        f0.append(f[cut])
        st.append(np.where(f[cut] > 0, q[cut], 0.0))
        en.append(p[cut])
        if (a + 3000) * HOP > len(x):
            break
    return np.concatenate(f0).astype(np.float32), np.concatenate(st).astype(np.float32), np.concatenate(en).astype(np.float32)


def second_voice(x, f0, energy):
    """Por trama: (tono de la segunda voz o 0, energia de lo que queda / energia total).

    Peine con el periodo de la voz principal: x(t) - x(t - T). Con una sola voz lo que queda es aire y restos
    sin tono; con dos, la segunda sigue teniendo un tono propio y seguido."""
    n = len(f0)
    if n == 0 or not (f0 > 0).any():
        return np.zeros(n, np.float32), np.zeros(n, np.float32)
    idx = np.flatnonzero(f0 > 0)
    per = np.interp(np.arange(len(x)), idx * HOP, SR / f0[idx])
    t = np.arange(len(x))
    # Media de los dos vecinos (un periodo antes y uno despues): tolera mejor que el tono suba o baje.
    prev = np.interp(t - per, t, x)
    nxt = np.interp(t + per, t, x)
    y = (x - 0.5 * (prev + nxt)).astype(np.float32)
    y[: int(SR / F0_MIN)] = 0
    y[-int(SR / F0_MIN) :] = 0
    f2, s2, p2 = pitch_track(y, floor=1e-4)
    f2, p2 = f2[:n], p2[:n]
    ratio = p2 / np.maximum(energy, 1e-12)
    return np.where(f0 > 0, f2, 0.0).astype(np.float32), ratio.astype(np.float32)


def _mel_bank(n_mels, n_fft, lo, hi):
    mel = lambda f: 2595.0 * np.log10(1.0 + f / 700.0)
    edges = 700.0 * (10.0 ** (np.linspace(mel(lo), mel(hi), n_mels + 2) / 2595.0) - 1.0)
    f = np.linspace(0, SR / 2, n_fft // 2 + 1)
    w = np.zeros((n_mels, len(f)), np.float32)
    for i in range(n_mels):
        a, b, c = edges[i : i + 3]
        w[i] = np.maximum(0, np.minimum((f - a) / (b - a), (c - f) / (c - b)))
        w[i] /= w[i].sum() + 1e-9
    return w


_BANK = None
N_FFT = 1024
N_CEPS = 16


def cepstra(x):
    """[tramas, N_CEPS]: coeficientes cepstrales mel 1..N_CEPS (sin el 0, que solo dice el volumen)."""
    global _BANK
    if _BANK is None:
        _BANK = _mel_bank(32, N_FFT, 100.0, 7600.0)
    win = np.hanning(512).astype(np.float32)
    fr = frames(x, 512)
    out = []
    for a in range(0, len(fr), 6000):
        p = np.abs(sfft.rfft(fr[a : a + 6000] * win, N_FFT, axis=1)) ** 2
        m = np.log(p @ _BANK.T + 1e-9)
        out.append(sfft.dct(m, type=2, axis=1, norm="ortho")[:, 1 : N_CEPS + 1])
    return np.concatenate(out).astype(np.float32)


def band_levels(x):
    """Energia por trama en graves (100-1000 Hz), medios (1-4 kHz) y agudos (4-8 kHz), en dB."""
    win = np.hanning(512).astype(np.float32)
    fr = frames(x, 512)
    f = np.linspace(0, SR / 2, 257)
    sel = [(f >= a) & (f < b) for a, b in ((100, 1000), (1000, 4000), (4000, 8000))]
    out = []
    for a in range(0, len(fr), 6000):
        p = np.abs(sfft.rfft(fr[a : a + 6000] * win, axis=1)) ** 2 / (win @ win)
        out.append(np.stack([p[:, s].sum(axis=1) for s in sel], axis=1) / 256.0)
    return 10 * np.log10(np.concatenate(out) + 1e-12).astype(np.float32)


def smooth_runs(mask, min_len):
    """Quita de una mascara las rachas de menos de min_len tramas."""
    lab, n = ndimage.label(mask)
    if n == 0:
        return mask
    size = ndimage.sum(mask, lab, np.arange(1, n + 1))
    keep = np.concatenate(([False], size >= min_len))
    return keep[lab]
