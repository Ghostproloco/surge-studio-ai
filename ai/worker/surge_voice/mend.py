"""Repaso de la voz que dejan las dos redes (roformer.py), y cuanto se ha estropeado en cada momento (RICJURAM STUDIOS).

Donde la musica tapa la voz, la red no la recupera a medias: la borra. Quedan agujeros de silencio digital, sobre todo en los agudos,
que casi no se oyen pero que la voz entrenada aprende y repite: es una buena parte de lo que suena metalico. El entrenamiento mira el
logaritmo de cada banda, y para el un agujero es un error enorme.

mend(): de lo que quita la segunda red se deja una decima parte; en los agudos, lo que ella pone a cero se recupera de la primera al
nivel que la propia segunda red da para esa zona (asi las colas de la reverb siguen fuera); y ningun hueco de los agudos baja mas de
12 dB de lo que suena a su lado. Eso queda por debajo de lo que el oido distingue.

hurt(): sin conocer la voz original se sabe donde ha salido mal, porque depende de cuanto la tapaba lo que se ha quitado, banda a banda.
"""
import numpy as np
from scipy import ndimage

from .clean import Frames
from .mel import mel_filterbank

STEP = 0.05                  # hurt() da un valor cada 50 ms, como los niveles de clean.py
KEEP = 0.1                   # de lo que quita la segunda red
TOP = (3000.0, 6000.0)       # los agudos empiezan aqui y lo son del todo aqui
FLOOR = 10 ** (-12.0 / 20)   # hasta donde puede bajar un hueco respecto a su zona
TINY = 1e-14


def _zone(P, fps, ms, octaves):
    """Media de la energia alrededor: unos milisegundos a cada lado y un trozo de octava, que crece con la frecuencia."""
    P = ndimage.uniform_filter1d(P, max(1, int(round(ms / 1000.0 * fps)) | 1), axis=0, mode="nearest")
    k = np.arange(P.shape[1])
    lo = np.floor(k * 2.0 ** (-octaves / 2)).astype(int)
    hi = np.minimum(len(k), np.ceil(k * 2.0 ** (octaves / 2)).astype(int) + 1)
    c = np.zeros((len(P), len(k) + 1))
    np.cumsum(P, axis=1, out=c[:, 1:])
    return (np.maximum(c[:, hi] - c[:, lo], 0.0) / (hi - lo)).astype(np.float32)


def _power(Z):
    return Z.real ** 2 + Z.imag ** 2


def _fill(X, V, D, high, fps):
    pv = _power(V)
    left = np.sqrt(np.minimum(_zone(_power(D), fps, 60, 1.0) / (_zone(pv, fps, 60, 1.0) + TINY), 1.0))
    Y = D + KEEP * (V - D)
    Y += np.maximum(high * left - np.sqrt(_power(Y) / (pv + TINY)), 0.0) * V
    # A que nivel suena la voz alrededor: cuentan mas los sitios que la primera red casi no toco. Y solo se rellena lo que ella ha borrado.
    py, trust = _power(Y), np.sqrt(np.minimum(pv / (_power(X) + TINY), 1.0))
    near = _zone(trust * py, fps, 60, 0.5) / (_zone(trust, fps, 60, 0.5) + 1e-6)
    return Y + np.maximum(np.sqrt(high * near) * (1.0 - trust) * FLOOR - np.sqrt(py), 0.0) * X / (np.abs(X) + 1e-12)


def mend(x, v, d, sr):
    """x: la cancion; v: lo que saca la primera red; d: lo que deja la segunda. Los tres en mono y del mismo largo."""
    fr = Frames(sr)
    X, V, D = (fr.forward(z) for z in (x, v, d))
    hz = np.arange(X.shape[1]) * sr / fr.n
    high = np.clip(np.log(np.maximum(hz, 1.0) / TOP[0]) / np.log(TOP[1] / TOP[0]), 0.0, 1.0).astype(np.float32)
    Y = np.empty_like(D)
    for a in range(0, len(Y), 1000):  # por partes de 8 s: un bloque entero de una vez ocuparia medio giga. Con unas tramas a cada lado da lo mismo
        i = max(0, a - 16)
        Y[a : a + 1000] = _fill(X[i : a + 1016], V[i : a + 1016], D[i : a + 1016], high, fr.fps)[a - i : a - i + 1000]
    return fr.inverse(Y, len(x))


def hurt(x, y, sr):
    """Error que se espera en la voz 'y' (dB, en el espectro que mira el entrenamiento) cada 50 ms, por lo que la tapaba lo que se le ha quitado a 'x'.
    Sin numero (nan) donde no hay voz."""
    fr = Frames(sr)
    bank = mel_filterbank(sr, fr.n, 80, 0.0, 15000.0).T
    py, pr = (_power(fr.forward(z)) @ bank + TINY for z in (y, x - y))
    over = 1.4 + 0.27 * np.maximum(10.0 * np.log10(pr / py) + 6.0, 0.0).mean(axis=1)  # la recta sale de canciones de voz conocida
    level = ndimage.uniform_filter1d(py.sum(axis=1), 3, mode="nearest")
    voice = level > level[level > np.percentile(level, 98) * 1e-3].mean() * 1e-3
    n = int(np.ceil(len(x) / sr / STEP))
    at = np.minimum(((np.arange(len(over)) - 1.5) / fr.fps / STEP).clip(0).astype(int), n - 1)
    total, count = np.bincount(at[voice], over[voice], n), np.bincount(at[voice], minlength=n)
    return np.where(count > 0, total / np.maximum(count, 1), np.nan)
