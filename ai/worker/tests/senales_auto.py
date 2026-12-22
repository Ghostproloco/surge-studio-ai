"""Senales sinteticas para probar la voz automatica: voces, musica, ruido, salas y un separador que hace trampa.

Todo sale de aqui, con semilla: no hay ninguna grabacion en las pruebas."""
import copy
import functools
import hashlib
import math
import os
import sys

import numpy as np
from scipy import signal

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from surge_voice import clean, pick  # noqa: E402

VOCALES = ((730, 1200, 2550, 3500), (520, 1850, 2500, 3500), (300, 2250, 2950, 3600), (560, 900, 2450, 3400), (330, 800, 2300, 3300))
ANCHOS = (90, 110, 160, 220)


def _formantes(x, sr, vocal, garganta, rng):
    y = np.zeros(len(x))
    for k, (f, b) in enumerate(zip(vocal, ANCHOS)):
        f = f * garganta * (1 + 0.04 * rng.randn())
        r, w = math.exp(-math.pi * b / sr), 2 * math.pi * f / sr
        y += 0.5 ** k * signal.lfilter([1 - r], [1, -2 * r * math.cos(w), r * r], x)
    return y


def voz(segundos, sr=24000, tono=125.0, garganta=1.0, semilla=0, nivel_db=-23.0, pausa=(0.65, 1.0), frase=(1.8, 3.6), fondo_db=-85.0, varia=3.0):
    """Alguien que habla: pulsos con entonacion, vocales, eses y pausas. Devuelve (audio, [(inicio, fin) de cada frase])."""
    rng = np.random.RandomState(semilla)
    n = int(segundos * sr)
    x, partes, t = np.zeros(n), [], int(0.4 * sr)
    paso = 0.0
    while t < n - int(1.2 * sr):
        fin = min(n - int(0.3 * sr), t + int(rng.uniform(*frase) * sr))
        ini, st = t, rng.uniform(-1, varia)
        while t < fin - int(0.08 * sr):
            d = min(fin - t, int(rng.uniform(0.13, 0.26) * sr))
            st = 0.6 * st + rng.uniform(-varia, varia) * 0.6 - 0.15
            f0 = tono * 2 ** ((st + 0.5 * np.sin(np.linspace(0, 3, d))) / 12)
            fase = paso + np.cumsum(f0 / sr)
            paso = fase[-1] % 1.0
            pulso = np.diff(np.floor(fase), prepend=np.floor(fase[0])) * 6.0 + 0.02 * rng.randn(d)
            y = _formantes(signal.lfilter([1], [1, -0.96], pulso), sr, VOCALES[rng.randint(5)], garganta, rng)
            e = np.minimum(np.linspace(0, 8, d), 1) * np.minimum(np.linspace(6, 0, d), 1) * rng.uniform(0.6, 1.0)
            y = y * e
            if rng.rand() < 0.35:  # una ese al principio de la silaba
                m = min(d, int(0.06 * sr))
                y[:m] = 0.25 * np.std(y) * signal.lfilter([1, -0.95], [1], rng.randn(m)) * np.hanning(m)
            x[t : t + d] += y
            t += d
        partes.append((ini / sr, t / sr))
        t += int(rng.uniform(*pausa) * sr)
    act = np.sqrt(np.mean(x[np.abs(x) > 1e-3 * np.abs(x).max()] ** 2))
    x = x / act * 10 ** (nivel_db / 20) + 10 ** (fondo_db / 20) * rng.randn(n)
    return x.astype(np.float32), partes


def susurro(segundos, sr=24000, semilla=0, nivel_db=-34.0):
    rng = np.random.RandomState(semilla)
    n, x, t = int(segundos * sr), np.zeros(int(segundos * sr)), int(0.4 * sr)
    while t < n - int(0.6 * sr):
        d = int(rng.uniform(0.15, 0.25) * sr)
        d = min(d, n - t)
        y = _formantes(signal.lfilter([1, -0.9], [1], rng.randn(d)), sr, VOCALES[rng.randint(5)], 1.0, rng)
        y = signal.lfilter([1, -0.95], [1], y)
        x[t : t + d] += y / np.std(y) * np.hanning(d)
        t += int(0.8 * d) if rng.rand() < 0.93 else d + int(0.7 * sr)
    x *= 10 ** (nivel_db / 20) / np.sqrt(np.mean(x[np.abs(x) > 0] ** 2))
    return (x + 10 ** (-85 / 20) * rng.randn(n)).astype(np.float32)


def musica(segundos, sr=24000, semilla=0):
    """Acordes, bajo y bombo sin parar. RMS 0,1."""
    rng = np.random.RandomState(100 + semilla)
    n = int(segundos * sr)
    t, x = np.arange(n) / sr, np.zeros(n)
    raiz = 110.0 * 2 ** (rng.randint(0, 12) / 12)
    for i in range(int(segundos) + 1):
        s = slice(int(i * sr), min(n, int((i + 1) * sr)))
        tt = t[s] - i
        base = raiz * 2 ** ((0, 5, 7, 3)[i % 4] / 12)
        for iv in (0, 4, 7, 12):
            for k in range(1, 7):
                x[s] += np.sin(2 * np.pi * base * 2 ** (iv / 12) * k * t[s] + iv) / k * np.exp(-0.4 * tt)
        x[s] += 1.5 * np.sin(2 * np.pi * base / 2 * t[s]) * np.exp(-1.5 * tt)
        x[s] += 3 * np.sin(2 * np.pi * (50 * tt + 6 * (1 - np.exp(-tt * 30)))) * np.exp(-tt * 9)
    return (0.1 * x / np.sqrt(np.mean(x ** 2))).astype(np.float32)


def ruido(tipo, segundos, sr=24000, semilla=0):
    """blanco | rosa | zumbido (50 Hz y multiplos). RMS 0,1."""
    rng = np.random.RandomState(200 + semilla)
    n = int(segundos * sr)
    if tipo == "zumbido":
        t = np.arange(n) / sr
        x = sum(a * np.sin(2 * np.pi * 50.03 * k * t + k) for k, a in ((1, 1.0), (2, 0.5), (3, 0.7), (5, 0.35), (7, 0.2), (9, 0.1)))
    else:
        x = rng.randn(n)
        if tipo == "rosa":
            X = np.fft.rfft(x)
            f = np.fft.rfftfreq(n, 1 / sr)
            x = np.fft.irfft(X / np.sqrt(np.maximum(f, 20.0)), n)
    return (0.1 * x / np.sqrt(np.mean(x ** 2))).astype(np.float32)


def nivel(x):
    """RMS de lo que suena (a menos de 30 dB de lo mas alto), en tramos de 50 ms sobre 24 kHz."""
    p = np.mean(x[: len(x) // 1200 * 1200].reshape(-1, 1200).astype(np.float64) ** 2, axis=1)
    return math.sqrt(p[p > np.percentile(p, 98) * 1e-3].mean())


def suma(v, o, snr_db):
    """voz + otro a snr_db por debajo. Devuelve (mezcla, lo sumado)."""
    o = o[: len(v)] * (nivel(v) / np.sqrt(np.mean(o[: len(v)] ** 2)) * 10 ** (-snr_db / 20))
    return (v + o).astype(np.float32), o.astype(np.float32)


def sala(x, sr=24000, rt60=0.6, drr_db=3.0, semilla=0):
    rng = np.random.RandomState(300 + semilla)
    n = int(rt60 * sr)
    ir = rng.randn(n) * 10 ** (-3 * np.arange(n) / n)
    ir[: int(0.002 * sr)] = 0
    ir *= 10 ** (-drr_db / 20) / np.sqrt(np.sum(ir ** 2))
    ir[0] = 1.0
    return signal.fftconvolve(x, ir)[: len(x)].astype(np.float32)


def si_sdr(est, ref):
    e, r = est.astype(np.float64) - est.mean(), ref.astype(np.float64) - ref.mean()
    a = np.dot(e, r) / np.dot(r, r)
    return 10 * math.log10(np.sum((a * r) ** 2) / (np.sum((e - a * r) ** 2) + 1e-20))


def con_musica(v, m):
    """Estereo que el separador de mentira sabe deshacer: izquierda = voz + musica, derecha = voz + 0,5 * musica. En mono
    la musica queda 2,5 dB mas baja que en 'm'."""
    return np.stack([v + m[: len(v)], v + 0.5 * m[: len(v)]]).astype(np.float32)


class Separador:
    """Hace lo que HTDemucs (devuelve voz, bateria, bajo y otros) con una cuenta exacta sobre las mezclas de con_musica()."""

    def __init__(self):
        self.tramos = 0

    def separate(self, x, sr):
        self.tramos += 1
        m = 2 * (x[0] - x[-1]) if len(x) == 2 else np.zeros(x.shape[1], np.float32)
        v, z = x[0] - m, np.zeros_like(x)
        ch = lambda a, b: np.stack([a, b])[: len(x)].astype(np.float32)
        return {"vocals": ch(v, v), "other": ch(m, 0.5 * m), "drums": z, "bass": z.copy()}


def con_memoria(f):
    """Recuerda el resultado de un calculo puro. Los recorridos limpian los mismos audios decenas de veces: el primero
    lo calcula de verdad y los demas reciben una copia, y asi la bateria tarda un minuto y no diez."""
    hecho = {}

    @functools.wraps(f)
    def g(*a, **kw):
        h = hashlib.sha1()
        for x in a + tuple(sorted(kw.items())):
            h.update(np.ascontiguousarray(x).tobytes() if isinstance(x, np.ndarray) else repr(x).encode())
        if h.digest() not in hecho:
            hecho[h.digest()] = f(*a, **kw)
        return copy.deepcopy(hecho[h.digest()])

    return g


PUROS = [(pick, "features", con_memoria(pick.features)), (clean, "reduce_noise", con_memoria(clean.reduce_noise)), (clean, "echo_level", con_memoria(clean.echo_level))]
