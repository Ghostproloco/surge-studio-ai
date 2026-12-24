"""Perfil de canto: la MANERA de cantar o rapear de una persona, sacada de las frases limpias con las que se entrena su voz.

Solo cuentas sobre la señal (NumPy y SciPy): el tono que ya saca RMVPE para entrenar, el nivel y la forma del espectro. No
necesita la letra ni la partitura, y no es una huella de voz: dice cómo canta, no quién es.

  measure(tomas)          -> dict pequeño (va en el manifiesto de la voz, en «manner»)
  aplicar(perfil, estilo) -> ajustes para una canción: Style, medidas para expression.py, registro, velocidad y entrega

Cada medida lleva cuántas veces se ha visto («n»). aplicar() se fía de ella según eso y rellena lo demás con lo del género:
con dos minutos cantados casi todo es suyo; con unos segundos, casi nada cambia.

El ritmo con el que canta («flow») lo saca flow.py de las mismas tomas. No es para aplicar(): lo usa quien compone la canción.
"""
import json
import math
import re
import sys
import zipfile

import numpy as np
import scipy.fft as sfft
from scipy import ndimage

FORMAT = 1
SR, HOP, STEP = 16000, 160, .01
REST = .12    # s sin voz a partir de los que una nota empieza de nuevo (el mismo valor que expression.py)
PAUSE = .22   # s de silencio que separan dos frases
LONG = .50    # s: desde aquí una nota puede llevar vibrato (el mismo valor que expression.py)

# ------------------------------------------------------------------------------------------------ utilidades


def _hann(n):
    n = max(1, int(n)) | 1
    w = np.hanning(n + 2)[1:-1]
    return w / w.sum()


def _smooth(v, n):
    w = _hann(n)
    return np.asarray(v, np.float64) if len(w) == 1 or len(v) == 0 else np.convolve(np.pad(v, len(w) // 2, mode="edge"), w, "valid")


def _runs(mask):
    d = np.diff(np.concatenate(([0], np.asarray(mask).astype(np.int8), [0])))
    return list(zip(np.flatnonzero(d == 1).tolist(), np.flatnonzero(d == -1).tolist()))


def _spread(v):
    """Desviación típica robusta."""
    v = np.asarray(v, np.float64)
    return 1.4826 * float(np.median(np.abs(v - np.median(v)))) if len(v) else 0.0


def _wq(v, w, q):
    """Percentiles pesados."""
    v, w = np.asarray(v, np.float64), np.asarray(w, np.float64)
    o = np.argsort(v)
    c = np.cumsum(w[o]) - .5 * w[o]
    return np.interp(np.asarray(q) / 100 * w.sum(), c, v[o])


def to_midi(f0):
    f0 = np.asarray(f0, np.float64)
    return np.where(f0 > 0, 69 + 12 * np.log2(np.maximum(f0, 1e-6) / 440), np.nan)


def to_hz(midi):
    return 440 * 2 ** ((midi - 69) / 12)


# ------------------------------------------------------------------------------------------------ espectro
_MEL = None


def _bank(n_fft=512, bands=26, lo=100.0, hi=7000.0):
    global _MEL
    if _MEL is None:
        mel = lambda f: 2595 * np.log10(1 + f / 700)
        edge = 700 * (10 ** (np.linspace(mel(lo), mel(hi), bands + 2) / 2595) - 1)
        f = np.linspace(0, SR / 2, n_fft // 2 + 1)
        up = (f[None] - edge[:-2, None]) / (edge[1:-1] - edge[:-2])[:, None]
        down = (edge[2:, None] - f[None]) / (edge[2:] - edge[1:-1])[:, None]
        w = np.maximum(0, np.minimum(up, down))
        _MEL = (w / (w.sum(1, keepdims=True) + 1e-9)).astype(np.float32)
    return _MEL


def look(x, n):
    """Por trama de 10 ms: nivel (dB), sonoridad de vocal (dB, 250-2800 Hz: no sube con las eses) y forma del espectro."""
    win = np.hanning(481)[:-1].astype(np.float32)
    x = np.asarray(x, np.float32)
    xp = np.pad(x, (240, 240 + HOP * 2))
    fr = np.lib.stride_tricks.sliding_window_view(xp, 480)[::HOP]
    f = np.linspace(0, SR / 2, 257)
    voice, whole = (f > 250) & (f < 2800), (f > 90) & (f < 7600)
    level, son, cep = [], [], []
    for a in range(0, min(len(fr), n), 4000):
        p = np.abs(sfft.rfft(fr[a:a + 4000] * win, 512, axis=1)) ** 2 / (512 * 120)
        level.append(10 * np.log10(p[:, whole].sum(1) + 1e-10))
        son.append(10 * np.log10(p[:, voice].sum(1) + 1e-10))
        m = 10 * np.log10(p @ _bank().T + 1e-9)
        cep.append(sfft.dct(m, type=2, axis=1, norm="ortho")[:, 1:13])
    level, son, cep = (np.concatenate(v)[:n] for v in (level, son, cep))
    if len(level) < n:
        more = n - len(level)
        level, son, cep = np.pad(level, (0, more), constant_values=-100), np.pad(son, (0, more), constant_values=-100), np.pad(cep, ((0, more), (0, 0)))
    return level.astype(np.float64), son.astype(np.float64), cep.astype(np.float64)


# ------------------------------------------------------------------------------------------------ vibrato
VIB_WIN = 44                          # tramas: algo más de dos vueltas a 5 Hz
VIB_F = np.arange(3.4, 9.21, .2)      # Hz que se prueban
VIB_OK = (4.0, 8.6)
VIB_FIT, VIB_LEAST = .68, .13         # parte de la curva que explica una sola onda, y semitonos a cada lado
_BASIS = None


def _basis():
    """Ondas de cada frecuencia, sin lo que ya explicaría una curva suave (parábola), en base ortonormal."""
    global _BASIS
    if _BASIS is None:
        t = (np.arange(VIB_WIN) - (VIB_WIN - 1) / 2) * STEP
        q, _ = np.linalg.qr(np.stack([np.ones_like(t), t, t * t], 1))
        waves = []
        for f in VIB_F:
            w = np.stack([np.cos(2 * np.pi * f * t), np.sin(2 * np.pi * f * t)], 1)
            waves.append(np.linalg.qr(w - q @ (q.T @ w))[0])
        _BASIS = q, np.stack(waves)  # [F, N, 2]
    return _BASIS


_TWICE = None


def _double():
    """Las mismas ondas con su doble."""
    global _TWICE
    if _TWICE is None:
        t = (np.arange(VIB_WIN) - (VIB_WIN - 1) / 2) * STEP
        q, _ = np.linalg.qr(np.stack([np.ones_like(t), t, t * t], 1))
        out = []
        for f in VIB_F:
            w = np.stack([g(2 * np.pi * m * f * t) for m in (1, 2) for g in (np.cos, np.sin)], 1)
            out.append(np.linalg.qr(w - q @ (q.T @ w))[0])
        _TWICE = np.stack(out)
    return _TWICE


def vibrato(p):
    """De un tramo seguido de tono (semitonos): la onda que lleva encima, su ancho en cada trama y su frecuencia. Se ajusta una
    onda en ventanas de 0,44 s; solo cuenta donde ella sola explica casi todo lo que se mueve el tono."""
    n = len(p)
    wave, wide, rate = np.zeros(n), np.zeros(n), np.zeros(n)
    none = np.zeros(0, int), np.zeros(0, int)
    if n < VIB_WIN:
        return wave, wide, rate, none
    q, waves = _basis()
    y = np.lib.stride_tricks.sliding_window_view(np.asarray(p, np.float64), VIB_WIN)
    at = np.arange(0, len(y), 2)
    y = y[at]
    y = y - (y @ q) @ q.T
    c = np.einsum("wn,fnk->wfk", y, waves)
    e = (c * c).sum(2)
    k = e.argmax(1)
    row = np.arange(len(y))
    top = e[row, k]
    fit = top / ((y * y).sum(1) + VIB_WIN * .03 ** 2)
    amp = np.sqrt(2 * top / VIB_WIN)
    # frecuencia fina: parábola por los tres valores de alrededor
    i = np.clip(k, 1, len(VIB_F) - 2)
    a, b, d = e[row, i - 1], e[row, i], e[row, i + 1]
    den = a - 2 * b + d
    f = VIB_F[i] + .2 * np.clip(np.where(np.abs(den) > 1e-12, .5 * (a - d) / np.where(np.abs(den) > 1e-12, den, 1), 0), -1, 1)
    ok = (fit > VIB_FIT) & (amp > VIB_LEAST) & (f > VIB_OK[0]) & (f < VIB_OK[1]) & (amp < 2.5)
    if not ok.any():
        return wave, wide, rate, none
    taper = np.hanning(VIB_WIN + 2)[1:-1]
    norm = np.zeros(n)
    np.add.at(norm, (at[:, None] + np.arange(VIB_WIN)).ravel(), np.tile(taper, len(at)))
    s = np.einsum("wnk,wk->wn", waves[k[ok]], c[ok, k[ok]]) * taper
    idx = (at[ok][:, None] + np.arange(VIB_WIN)).ravel()
    np.add.at(wave, idx, s.ravel())
    np.add.at(wide, idx, (amp[ok][:, None] * taper).ravel())
    hz, has = np.zeros(n), np.zeros(n)
    np.add.at(hz, idx, (f[ok][:, None] * taper).ravel())
    np.add.at(has, idx, np.tile(taper, int(ok.sum())))
    norm = np.maximum(norm, 1e-6)
    return wave / norm, wide / norm, np.where(has > 0, hz / np.maximum(has, 1e-9), 0), (at[ok], k[ok])


def still(v, windows):
    """Quita de una medida [tramas] o [tramas, C] lo que sube y baja al compás del vibrato (y al doble): los armónicos cruzan los
    formantes y el nivel tiembla con ellos, y sin esto cada vuelta del vibrato parecería una sílaba."""
    at, k = windows
    if not len(at):
        return v
    flat = v.ndim == 1
    v = v[:, None] if flat else v
    y = np.lib.stride_tricks.sliding_window_view(v, VIB_WIN, axis=0)[at]  # [W, C, N]
    b = _double()[k]  # [W, N, 4]
    c = np.einsum("wcn,wnk->wck", y, b)
    taper = np.hanning(VIB_WIN + 2)[1:-1]
    s = np.einsum("wnk,wck->wnc", b, c) * taper[None, :, None]
    idx = (at[:, None] + np.arange(VIB_WIN)).ravel()
    out, norm = np.zeros_like(v), np.zeros(len(v))
    np.add.at(out, idx, s.reshape(-1, v.shape[1]))
    np.add.at(norm, idx, np.tile(taper, len(at)))
    out = v - out / np.maximum(norm, .5)[:, None]
    return out[:, 0] if flat else out


# ------------------------------------------------------------------------------------------------ notas
GRID, SWITCH, ODD = .25, 9.0, .35
MOVING = 9.0  # semitonos por segundo a partir de los que el tono está de paso


def steps(p):
    """Reparte un tramo seguido de tono en escalones: camino de menor coste entre alturas fijas. [(inicio, fin, altura)]."""
    p = np.asarray(p, np.float64)
    if len(p) < 4:
        return []
    levels = np.arange(np.floor(p.min()), np.ceil(p.max()) + GRID, GRID)
    cost = np.minimum(np.abs(p[:, None] - levels[None]) / ODD, 3.0)
    acc, back = cost[0].copy(), np.empty((len(p), len(levels)), np.int32)
    own = np.arange(len(levels))
    for t in range(1, len(p)):
        j = int(acc.argmin())
        jump = acc[j] + SWITCH
        stay = acc <= jump
        back[t] = np.where(stay, own, j)
        acc = np.where(stay, acc, jump) + cost[t]
    s = int(acc.argmin())
    path = np.empty(len(p), int)
    for t in range(len(p) - 1, -1, -1):
        path[t] = s
        s = int(back[t][s])
    cut = np.flatnonzero(np.diff(path)) + 1
    edge = np.concatenate(([0], cut, [len(p)]))
    pace = np.abs(np.gradient(_smooth(p, 5))) / STEP  # semitonos por segundo
    seg = []
    for a, b in zip(edge[:-1].tolist(), edge[1:].tolist()):
        # Lo que está de paso no es una nota: ni lo muy corto ni un escalón en mitad de un deslizamiento largo.
        if b - a >= 6 and (np.median(pace[a:b]) < MOVING or b - a >= 20):
            seg.append([a, b])
    seg = seg or [[0, len(p)]]
    height = lambda a, b: float(np.median(p[a + (b - a) // 5: max(a + (b - a) // 5 + 1, b - (b - a) // 5)]))
    out = [seg[0] + [height(*seg[0])]]
    for a, b in seg[1:]:
        h = height(a, b)
        if abs(h - out[-1][2]) < .45:
            out[-1][1] = b
            out[-1][2] = height(out[-1][0], b)
        else:
            out.append([a, b, h])
    return [tuple(o) for o in out]


# ------------------------------------------------------------------------------------------------ sílabas
# Cuándo dos picos de sonoridad son dos sílabas y no una con un temblor: cuánto baja entre ellos, cuánto cambia el timbre, si en medio se
# calla la voz y lo juntos que están. Pesos ajustados con frases de recuento conocido.
SYL = {"dip": .26, "color": .125, "mute": 1.2, "near": 3.8, "bias": -2.8}


def syllables(son, cep, voiced, loud):
    """Sílabas de una toma: [(inicio de la vocal, punto más fuerte, fin)], en tramas, por los picos de sonoridad."""
    s = _smooth(son, 5)
    soft = ndimage.uniform_filter1d(cep, 3, axis=0, mode="nearest")
    top = (s[1:-1] >= s[:-2]) & (s[1:-1] > s[2:])
    near = ndimage.maximum_filter1d(voiced.astype(np.int8), 5) > 0
    peaks = [int(i) for i in np.flatnonzero(top) + 1 if near[i] and s[i] > loud - 24]
    if not peaks:
        return []

    def bond(a, b):
        """Lo separados que están dos picos seguidos: por debajo de 0 son la misma sílaba."""
        v = a + int(np.argmin(s[a:b + 1]))
        dip = min(s[a], s[b]) - s[v]
        color = float(min(np.linalg.norm(soft[v] - soft[a]), np.linalg.norm(soft[v] - soft[b])))
        quiet = float((~voiced[a:b + 1]).sum()) * STEP / .06
        tight = max(0.0, 1 - (b - a) * STEP / .10)
        return SYL["dip"] * min(dip, 14) + SYL["color"] * min(color, 30) + SYL["mute"] * min(1.0, quiet) - SYL["near"] * tight + SYL["bias"], v

    marks = [bond(a, b) for a, b in zip(peaks, peaks[1:])]
    while marks:
        k = int(np.argmin([m[0] for m in marks]))
        if marks[k][0] > 0:
            break
        a, b = peaks[k], peaks[k + 1]
        lose = k + 1 if s[a] >= s[b] else k
        del peaks[lose]
        del marks[k]
        for j in (k - 1, k):
            if 0 <= j < len(marks):
                marks[j] = bond(peaks[j], peaks[j + 1])
    out = []
    for i, c in enumerate(peaks):
        lo = marks[i - 1][1] if i else max(0, c - 40)
        hi = marks[i][1] if i < len(marks) else min(len(s) - 1, c + 300)
        # la vocal empieza donde se ha subido la mitad desde el valle (como mucho, 9 dB por debajo del pico)
        edge = max(s[lo:c + 1].min() * .5 + s[c] * .5, s[c] - 9)
        rise = np.flatnonzero(s[lo:c + 1] < edge)
        start = lo + (int(rise[-1]) + 1 if len(rise) else 0)
        drop = np.flatnonzero(s[c:hi + 1] < max(s[c] - 14, loud - 30))
        out.append((start, c, c + (int(drop[0]) if len(drop) else hi - c)))
    return out


# Con las características de HuBERT que ya se sacan para entrenar (dataset.py, 3_feature768) las sílabas no dependen del nivel: una capa
# lineal muy pequeña (sonidos.npz) dice qué clase de sonido suena cada 20 ms, igual cantando que hablando.
CLASSES = "_ a e i o u w N L B S P".split()  # silencio, vocales, semivocales, nasales, líquidas, suaves (b d g), fricativas y oclusivas
_SOUNDS = None
TURN = 3.5  # lo que cuesta cambiar de sonido


def _sounds():
    global _SOUNDS
    if _SOUNDS is None:
        import os

        path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sonidos.npz")
        _SOUNDS = False
        if os.path.isfile(path):
            with np.load(path, allow_pickle=False) as z:
                _SOUNDS = z["w"].astype(np.float32), z["mean"].astype(np.float32)
    return _SOUNDS


def spoken_sounds(feat, n):
    """Probabilidad de cada clase de sonido por trama de 10 ms, o None si no hay con qué."""
    net = _sounds()
    if not net or feat is None or len(feat) < 5 or feat.shape[1] != net[0].shape[0] - 1:
        return None
    s = (np.asarray(feat, np.float32) - net[1]) @ net[0][:-1] + net[0][-1]
    p = np.exp(s - s.max(1, keepdims=True))
    p = np.repeat(p / p.sum(1, keepdims=True), 2, axis=0)[:n]
    return np.pad(p, ((0, n - len(p)), (0, 0)), mode="edge")


def syllables_by_sound(p, son, voiced):
    """Sílabas por los sonidos: cada vocal, separada de la siguiente por una consonante o por otra vocal que dura lo suyo."""
    # camino más creíble: cambiar de sonido cuesta, así que uno de 20 ms suelto no cuenta
    cost = -np.log(np.maximum(p, 1e-4))
    acc, back, own = cost[0].copy(), np.empty(p.shape, np.int8), np.arange(p.shape[1])
    for t in range(1, len(p)):
        j = int(acc.argmin())
        stay = acc <= acc[j] + TURN
        back[t] = np.where(stay, own, j)
        acc = np.where(stay, acc, acc[j] + TURN) + cost[t]
    path, k = np.empty(len(p), int), int(acc.argmin())
    for t in range(len(p) - 1, -1, -1):
        path[t] = k
        k = int(back[t][k])
    vowel = (path >= 1) & (path <= 5) & (ndimage.maximum_filter1d(voiced.astype(np.int8), 7) > 0)
    out, s = [], _smooth(son, 5)
    for a, b in _runs(vowel):
        cut = [a] + [i for i in range(a + 1, b) if path[i] != path[i - 1]] + [b]
        # dos vocales pegadas («mi-a») son dos sílabas si cada una dura; si no, es un diptongo
        parts = [[a, b]] if len(cut) <= 2 else [[x, y] for x, y in zip(cut, cut[1:])]
        k = 0
        while len(parts) > 1 and k < len(parts):
            if parts[k][1] - parts[k][0] < 9:
                j = k - 1 if k else 1
                parts[j] = [min(parts[j][0], parts[k][0]), max(parts[j][1], parts[k][1])]
                del parts[k]
                k = 0
            else:
                k += 1
        out += [(x, x + int(np.argmax(s[x:y])), y) for x, y in parts if y - x >= 3]
    return out


# ------------------------------------------------------------------------------------------------ una toma
class Take:
    """Una toma (una frase o varias seguidas de la misma grabación), con todo lo que se ve en ella."""

    def __init__(self, x, f0, src=0, at=0.0, level=None, syl=None, feat=None):
        """level y syl: nivel (dB) por trama y sílabas, si ya se saben (en las pruebas, sin audio). feat: HuBERT, 50 por segundo."""
        self.f0 = np.asarray(f0, np.float64)
        n = self.n = len(self.f0)
        self.src, self.at, self.known = src, at, syl
        self.level, self.son, self.cep = look(x, n) if x is not None else (np.asarray(level, np.float64), np.asarray(level, np.float64).copy(), np.zeros((n, 12)))
        self.sounds = spoken_sounds(feat, n)
        self.midi = to_midi(self.f0)
        self.soft = _smooth(self.level, 5)
        self.song = np.zeros(n, bool)  # tramas de frases cantadas
        self.notes, self.phrases, self.syl = [], [], []

    def sung(self, a, b):
        return bool(self.song[(a + b) // 2])

    def study(self, loud, floor):
        """loud: nivel de la voz a pleno (dB); floor: por debajo no hay voz."""
        self.loud = loud
        v = (self.f0 > 0) & (self.level > max(loud - 32, floor))
        v = ndimage.binary_opening(v, np.ones(4))
        self.voiced = v
        self.wave, self.wide, self.rate = np.zeros(self.n), np.zeros(self.n), np.zeros(self.n)
        self.flat = self.midi.copy()  # el tono sin el vibrato
        for a, b in _runs(v):
            p = self.midi[a:b]
            w, d, r, win = vibrato(p)
            self.wave[a:b], self.wide[a:b], self.rate[a:b] = w, d, r
            self.son[a:b], self.cep[a:b] = still(self.son[a:b], win), still(self.cep[a:b], win)
            self.flat[a:b] = p - w
            for i, j, h in steps(self.flat[a:b]):
                self.notes.append({"a": a + i, "b": a + j, "m": h, "run": a, "end": b})
        self.syl = self.known if self.known is not None else syllables_by_sound(self.sounds, self.son, v) if self.sounds is not None else \
            syllables(self.son, self.cep, v, _loud(self.son))
        self._phrases(max(loud - 34, floor))

    def _phrases(self, thr):
        on = (self.level > thr) & (ndimage.maximum_filter1d(self.voiced.astype(np.int8), 41) > 0)  # aire suelto no es frase
        parts = []
        for a, b in _runs(on):
            if parts and (a - parts[-1][1]) * STEP < PAUSE:
                parts[-1][1] = b
            else:
                parts.append([a, b])
        for a, b in parts:
            if self.voiced[a:b].sum() * STEP < .25:
                continue
            self.phrases.append({"a": a, "b": b, "syl": [s for s in self.syl if a <= s[1] < b],
                                 "notes": [n for n in self.notes if a <= (n["a"] + n["b"]) / 2 < b]})


def _loud(level):
    live = level[level > -75]
    return float(np.percentile(live, 90)) if len(live) else -100.0


# ------------------------------------------------------------------------------------------------ medidas
def _mid(v, digits=3, least=3):
    v = np.asarray(v, np.float64)
    v = v[np.isfinite(v)]
    return round(float(np.median(v)), digits) if len(v) >= least else None


def _holds(t):
    """Vocales sostenidas: lo que dura una nota dentro de una sola sílaba. [(inicio, fin, nota)]"""
    starts = np.array([s[0] for s in t.syl], int)
    for n in t.notes:
        cut = [n["a"]] + [int(s) for s in starts if n["a"] + 8 < s < n["b"] - 5] + [n["b"]]
        for a, b in zip(cut, cut[1:]):
            yield a, b, n


SAMPLES = 24  # casos de cada cosa que se guardan


def _sampler(rows, by, digits=3):
    """Un muestrario: hasta 24 casos de los que ha hecho de verdad, repartidos por todo lo que hay. Al cantar se copia uno entero, el que más
    se parezca a la nota que toca: con medias, todas las notas saldrían iguales y a medio camino de todo."""
    rows = sorted((r for r in rows if np.isfinite(r).all()), key=lambda r: r[by])
    pick = np.unique(np.linspace(0, len(rows) - 1, min(SAMPLES, len(rows))).round().astype(int)) if rows else []
    return [[round(float(x), digits) for x in rows[i]] for i in pick]


SMEAR = .06  # s que se retrasa el arranque del vibrato por medir con ventanas (comprobado con curvas conocidas)


def _vibratos(takes):
    """Las notas largas, una a una: las que llevan vibrato, con el suyo; las demás, con anchura 0."""
    out = []
    for t in takes:
        for a, b, n in _holds(t):
            size = (b - a) * STEP
            if size < LONG or not t.sung(a, b):
                continue
            w = t.wide[a:b]
            out.append({"size": size, "rate": 0.0, "depth": 0.0, "wait": 0.0, "grow": 0.0})
            if w.max(initial=0) < VIB_LEAST:
                continue
            on = w > max(.5 * np.percentile(w[w > 0], 90), .5 * VIB_LEAST)
            i, j = max(_runs(on), key=lambda r: r[1] - r[0])
            if (j - i) * STEP < .30:
                continue
            core = slice(a + i, a + j)
            big = float(np.percentile(t.wide[core], 80))
            grow = np.flatnonzero(w[i:j] > .85 * big)
            out[-1].update(rate=float(np.median(t.rate[core][t.rate[core] > 0])), depth=big, wait=max(0.0, i * STEP - SMEAR), grow=float(grow[0]) * STEP if len(grow) else 0.0)
    return out


def _vibrato_of(takes):
    notes = _vibratos(takes)
    if len(notes) < 3:
        return None
    v = [x for x in notes if x["depth"] > 0]
    out = {"n": len(v), "longs": len(notes), "often": round(len(v) / len(notes), 3)}
    if len(v) >= 3:
        rate = np.array([x["rate"] for x in v])
        late = np.array([x["wait"] for x in v if x["size"] >= .7] or [x["wait"] for x in v])
        out.update(rate=round(float(np.median(rate)), 2), rate_sd=round(_spread(rate), 2), depth=_mid([x["depth"] for x in v]),
                   depth_sd=round(_spread([x["depth"] for x in v]), 3), wait=round(float(np.median(late)), 3), grow=_mid([x["grow"] for x in v]))
    out["like"] = _sampler([[x["size"], x["rate"], x["depth"], x["wait"], x["grow"]] for x in notes], 0)
    return out


def _slides(takes):
    """Pasos de una nota a otra sin cortar la voz: lo que tardan (del 10 al 90 %) y lo que se pasan."""
    out = []
    for t in takes:
        for n, m in zip(t.notes, t.notes[1:]):
            if m["run"] != n["run"] or m["a"] - n["b"] > 30 or not t.sung(n["a"], m["b"]):
                continue
            up = m["m"] - n["m"]
            if abs(up) < 1.0 or abs(up) > 14 or n["b"] - n["a"] < 9 or m["b"] - m["a"] < 9:
                continue
            a, b = max(n["a"], n["b"] - 30), min(m["b"], m["a"] + 30)
            q = (t.flat[a:b] - n["m"]) / up
            mid = (n["b"] + m["a"]) // 2 - a
            cross = np.flatnonzero((q[:-1] < .5) & (q[1:] >= .5))
            if not len(cross):
                continue
            c = int(cross[np.argmin(np.abs(cross - mid))])
            early, late = np.flatnonzero(q[:c + 1] < .1), np.flatnonzero(q[c:] > .9)
            if not len(early) or not len(late):
                continue
            i, j = int(early[-1]), c + int(late[0])
            fine = lambda k, v: k + (v - q[k]) / (q[k + 1] - q[k] + 1e-9)  # entre tramas
            x10 = fine(i, .1)
            x90 = fine(j - 1, .9) if j > 0 else float(j)
            size = (x90 - x10) * STEP
            if size <= 0 or size > .5:
                continue
            after = q[j:j + 15]
            calm = t.wide[a + j: a + j + 15].max(initial=0) < VIB_LEAST
            out.append({"up": up, "size": size, "over": float((after.max() - 1) * abs(up)) if len(after) > 5 and calm else np.nan})
    return out


def _slide_of(takes):
    s = _slides(takes)
    if len(s) < 5:
        return None
    size, up = np.array([x["size"] for x in s]), np.abs([x["up"] for x in s])
    out = {"n": len(s), "time": round(float(np.median(size)), 4), "time_sd": round(_spread(size), 4), "over": _mid([x["over"] for x in s])}
    if len(s) >= 15 and up.std() > .5:  # los saltos grandes tardan más: s por semitono, con pendiente robusta
        o = np.argsort(up)
        lo, hi = o[: len(o) // 3], o[-(len(o) // 3):]
        out["per"] = round(float(np.clip((np.median(size[hi]) - np.median(size[lo])) / max(.5, np.median(up[hi]) - np.median(up[lo])), 0, .03)), 4)
        out["up"] = round(float(np.median(up)), 2)
    out["like"] = _sampler([[x["up"], x["size"], np.nan_to_num(x["over"], nan=_mid([y["over"] for y in s]) or 0.0)] for x in s], 0)
    return out


def _edges(takes):
    """Cómo se coge una nota tras un silencio y cómo se suelta la última: curvas respecto a la nota, alineadas al borde. Y, aparte, cuánto caen las
    que llevan el vibrato hasta el final: ahí la curva engaña (la última media vuelta parecería una caída o, más a menudo, una subida) y se compara
    la media de la última vuelta entera con la de las dos anteriores."""
    first, last, sinks = [], [], []
    gap = int(REST / STEP)
    shakes = lambda t, a, b: b > a and np.median(t.wide[a:b]) >= VIB_LEAST  # a un paso del borde: en el borde mismo, una caída sola también parece una onda
    for t in takes:
        on = t.voiced
        for n in t.notes:
            if n["b"] - n["a"] < 12 or not t.sung(n["a"], n["b"]):
                continue
            a, b = n["run"], n["end"]
            if n["a"] - a < 12 and a >= 2 and not on[max(0, a - gap):a].any() and t.level[a:a + 8].max(initial=-200) > t.loud - 26 and not shakes(t, a + 10, min(a + 35, n["b"])):
                first.append(np.pad(t.flat[a:min(a + 40, n["b"])] - n["m"], (0, 40), constant_values=np.nan)[:40])
            if b - n["b"] < 25 and not on[b:b + gap].any() and b + 3 < t.n:
                # hasta donde aún se oye: lo que queda detrás es la cola de la sala, que ya no se mueve
                ref = np.percentile(t.level[n["a"]:n["b"]], 70)
                heard = np.flatnonzero(t.level[n["a"]:b] > ref - 18)
                e = n["a"] + int(heard[-1]) + 1 if len(heard) else b
                near = slice(max(n["a"], e - 35), e - 10)
                if shakes(t, near.start, near.stop):
                    hz = t.rate[near]
                    turn = int(round(1 / STEP / np.median(hz[hz > 0]))) if (hz > 0).any() else 99
                    if e - 3 * turn >= n["a"]:
                        sinks.append(float(t.midi[e - 3 * turn:e - turn].mean() - t.midi[e - turn:e].mean()) * turn * STEP / .067)
                    continue
                last.append(np.pad((t.flat[max(n["a"], e - 40):e] - n["m"])[::-1], (0, 40), constant_values=np.nan)[:40])
    keep = lambda v: np.array([c for c in v if np.isfinite(c[2:10]).all() and np.abs(c[2:10]).max() < 9]).reshape(-1, 40)
    return keep(first), keep(last), sinks


def _attack(curves):
    """Notas cogidas desde abajo: cuántas, cuánto y en cuánto tiempo llegan."""
    if len(curves) < 4:
        return None
    later, soon = np.isfinite(curves[:, 18:35]).sum(1) >= 6, np.isfinite(curves[:, 12:20]).sum(1) >= 2
    settle = np.zeros(len(curves))
    with np.errstate(all="ignore"):
        settle[soon] = np.nanmedian(curves[soon, 12:20], axis=1)
        settle[later] = np.nanmedian(curves[later, 18:35], axis=1)
    c = curves - settle[:, None]
    deep = -c[:, 1:4].mean(1)
    low = deep > .5
    out = {"n": int(len(c)), "often": round(float(low.mean()), 3), "high": round(float((deep < -.5).mean()), 3)}
    if low.sum() >= 3:
        m = c[low][:, :18]
        m = np.array([np.median(v[np.isfinite(v)]) if np.isfinite(v).any() else 0.0 for v in m.T])  # donde ya no hay nota, ya ha llegado
        t, best = np.arange(1, 18) * STEP, None
        for tau in np.arange(.015, .121, .005):
            e = np.exp(-t / tau)
            d = -float(m[1:] @ e) / float(e @ e)
            err = float(((m[1:] + d * e) ** 2).sum())
            if best is None or err < best[0]:
                best = err, d, tau
        out.update(deep=round(best[1], 3), time=round(float(best[2]), 3))
    # cada ataque: cuánto por debajo (o por encima, en negativo) y lo que tarda en quedarse a un tercio
    rows = []
    for x, d in zip(c, deep):
        left = np.flatnonzero(-x[1:30] * np.sign(d) < .37 * abs(d))
        rows.append([d, (left[0] + 1) * STEP if len(left) else .12])
    out["like"] = _sampler(rows, 0)
    return out


SINK = .08  # s en los que se da por caída una nota con vibrato: en una vuelta solo se ve cuánto baja, no en cuánto tiempo


def _release(curves, sinks):
    """Finales de frase: cuántos se dejan caer (o suben) y cuánto. Los que llevan vibrato, aparte."""
    out = {}
    if len(curves) >= 4:
        fall = -curves[:, 0:3].mean(1)
        down = fall > .5
        out.update(n=int(len(curves)), often=round(float(down.mean()), 3), up=round(float((fall < -.5).mean()), 3))
        if down.sum() >= 3:
            c = curves[down][:, :30]
            c = np.nanmedian(c[:, np.isfinite(c).any(0)], axis=0)
            half = np.flatnonzero(-c < .25 * -c[0])
            out.update(deep=round(float(np.median(fall[down])), 3), time=round(float(half[0] if len(half) else 25) * STEP, 3))
        rows = []
        for x, d in zip(curves, fall):
            left = np.flatnonzero(-np.nan_to_num(x[:30]) * np.sign(d) < .37 * abs(d))
            rows.append([d, (left[0] + 1) * STEP if len(left) else .2])
        out["like"] = _sampler(rows, 0)
    if len(sinks) >= 4:
        v = np.array(sinks)
        down = v > .5
        out["wave"] = {"n": len(v), "often": round(float(down.mean()), 3), "deep": round(float(np.median(v[down])), 3) if down.sum() >= 3 else None,
                       "like": _sampler([[d if d > .5 else 0.0, SINK] for d in v], 0)}
    return out or None


def _tuning(takes):
    """Lo afinadas que están las notas respecto a la escala temperada (con el diapasón de cada grabación) y lo quietas."""
    off, still, weight = [], [], []
    for src in sorted({t.src for t in takes}):
        v, w = [], []
        for t in takes:
            for a, b, _n in _holds(t) if t.src == src else ():
                if b - a < 14 or not t.sung(a, b):
                    continue
                k = (b - a) // 5
                p = t.flat[a + k:b - k]
                v.append(float(np.median(p)))
                w.append(min(60, b - a))
                if t.wide[a:b].max() < VIB_LEAST:  # con vibrato encima no se sabe lo quieta que está
                    p = p[:40]
                    x = np.arange(len(p)) - (len(p) - 1) / 2
                    still.append(float(np.sqrt(np.mean((p - p.mean() - x * float((x @ p) / max(1e-9, x @ x))) ** 2))))
        if len(v) < 6:
            continue
        v, w = np.array(v), np.array(w, np.float64)
        d = v - np.angle(np.sum(w * np.exp(2j * np.pi * v))) / (2 * np.pi)
        off += (d - np.round(d)).tolist()
        weight += w.tolist()
    out = {}
    if len(off) >= 8:
        # Al azar, la mitad de las notas queda a más de un cuarto de semitono; con corrector duro, a menos de cinco centésimas.
        out.update(off=round(float(_wq(np.abs(off), weight, 50)) * 1.4826, 3), n=int(len(off)))
    if len(still) >= 8:
        out.update(still=round(float(np.median(still)), 4))
    return out or None


SPOKEN = .55  # parte de la voz que está quieta en una nota: cantando pasa de 0,75; hablando no llega a 0,5
FAST = 3.3    # sílabas por segundo a partir de las que lo cantado es rap melódico


def _kind(t, p):
    """Cantada, rap melódico o hablada: qué parte de la voz está quieta en una nota y lo deprisa que van las sílabas."""
    a, b = p["a"], p["b"]
    v = t.voiced[a:b]
    if v.sum() < 25:
        return None
    m, still = t.flat[a:b], np.zeros(b - a, bool)
    for n in p["notes"]:
        if n["b"] - n["a"] >= 10:
            i, j = max(0, n["a"] - a), n["b"] - a
            still[i:j] |= np.abs(m[i:j] - n["m"]) < .5
    p["still"] = float((still & v).sum() / v.sum())
    on = np.array([s[0] for s in p["syl"]]) * STEP
    gap = np.diff(on)
    gap = gap[gap < 1.6]
    p["rate"] = float(len(gap) / gap.sum()) if len(gap) >= 3 else None
    p["gaps"] = gap
    return "spoken" if p["still"] < SPOKEN else "melodic" if (p["rate"] or 0) > FAST else "sung"


def _pace(phrases):
    """Sílabas por segundo (sin contar las pausas de dentro) y lo desiguales que son."""
    ok = [p for p in phrases if p["rate"]]
    if len(ok) < 2 or sum(len(p["gaps"]) for p in ok) < 12:
        return None
    rate, w = np.array([p["rate"] for p in ok]), np.array([p["gaps"].sum() for p in ok])
    lo, mid, hi = _wq(rate, w, [15, 50, 85])
    uneven = [float(np.mean(np.abs(np.diff(p["gaps"])) / ((p["gaps"][1:] + p["gaps"][:-1]) / 2))) for p in ok if len(p["gaps"]) >= 4]
    return {"rate": round(float(mid), 2), "slow": round(float(lo), 2), "fast": round(float(hi), 2), "uneven": _mid(uneven, 2, 2), "n": int(sum(len(p["gaps"]) + 1 for p in ok))}


def _reach(takes):
    """Dónde canta: lo que dura cada altura, entre lo sostenido 0,1 s o más. En notas MIDI."""
    v, w = [], []
    for t in takes:
        for a, b, n in _holds(t):
            if b - a >= 10 and t.sung(a, b):
                v.append(n["m"])
                w.append((b - a) * STEP)
    if sum(w) < 5:
        return None
    v, w = np.array(v), np.array(w)
    q = _wq(v, w, [5, 25, 50, 75, 95])
    # Techo: la nota más aguda en la que se ha quedado de verdad (medio segundo en total, en notas de 0,15 s o más).
    long = w >= .15
    top = bottom = None
    if w[long].sum() > 3:
        o = np.argsort(-v[long])
        c = np.cumsum(w[long][o])
        top = float(v[long][o][np.searchsorted(c, .5)])
        o = np.argsort(v[long])
        c = np.cumsum(w[long][o])
        bottom = float(v[long][o][np.searchsorted(c, .5)])
    r1 = lambda x: None if x is None else round(float(x), 1)
    return {"low": r1(q[0]), "from": r1(q[1]), "mid": r1(q[2]), "to": r1(q[3]), "high": r1(q[4]), "top": r1(top), "bottom": r1(bottom), "seconds": round(float(w.sum()), 1)}


def _talk(phrases):
    """Rapeando o hablando: altura, cuánto se mueve de una sílaba a otra, cuánto baja la frase y cómo la cierra."""
    mid, span, drop, close, move = [], [], [], [], []
    for t, p in phrases:
        m = np.where(t.voiced, t.flat, np.nan)[p["a"]:p["b"]]
        d = np.abs(np.diff(m)) / STEP
        move.append(float(np.nanmedian(d)) if np.isfinite(d).sum() > 20 else np.nan)
        s = [(x[1], np.median(t.flat[max(p["a"], x[1] - 3): x[1] + 4])) for x in p["syl"]]
        s = np.array([x for x in s if np.isfinite(x[1])])
        if len(s) < 5:
            continue
        x = (s[:, 0] - s[0, 0]) / max(1, s[-1, 0] - s[0, 0])
        body = slice(0, len(s) - 1)
        k = np.polyfit(x[body], s[body, 1], 1)
        mid.append(float(np.median(s[:, 1])))
        drop.append(float(-k[0]))
        span.append(_spread(s[body, 1] - np.polyval(k, x[body])))
        v = np.flatnonzero(t.voiced[p["a"]:p["b"]])
        close.append(float(np.polyval(k, 1.0) - np.median(t.flat[p["a"] + v[-12:]])) if len(v) > 30 else np.nan)
    if len(mid) < 3:
        return None
    return {"n": len(mid), "mid": round(float(np.median(mid)), 1), "span": _mid(span, 2), "drop": _mid(drop, 2), "close": _mid(close, 2), "move": _mid(move, 1)}


def _force(phrases):
    """Dinámica: lo que se llevan unas sílabas de otras, lo que se apaga la frase y lo que sube la fuerza con cada semitono."""
    apart, slope, dx, dy = [], [], [], []
    for t, p in phrases:
        s = p["syl"]
        if len(s) < 5:
            continue
        y = np.array([np.max(t.soft[max(p["a"], c - 2): c + 3]) for _a, c, _b in s])
        x = np.array([c for _a, c, _b in s]) * STEP
        k = np.polyfit(x - x.mean(), y, 1)
        rest = y - np.polyval(k, x - x.mean())
        apart.append(float(np.sqrt(np.mean(np.clip(rest, -12, 12) ** 2) * len(s) / max(1, len(s) - 2))))
        slope.append(float(k[0]) * (x[-1] - x[0]))
        m = np.array([np.median(t.flat[max(p["a"], c - 3): c + 4]) for _a, c, _b in s])
        ok = np.isfinite(m)
        if ok.sum() >= 5:
            dx += (m[ok] - m[ok].mean()).tolist()
            dy += (rest[ok] - rest[ok].mean()).tolist()
    if len(apart) < 3:
        return None
    dx, dy = np.array(dx), np.clip(dy, -10, 10)
    lift = float(dx @ dy / max(1e-6, dx @ dx)) if len(dx) > 20 else None
    return {"n": len(apart), "apart": _mid(apart, 2), "fade": _mid(-np.array(slope), 2), "lift": None if lift is None else round(lift, 3)}


def _breaths(takes):
    """Aire que se oye antes de empezar una frase: cuántas veces, cuánto dura y lo fuerte que es respecto a la voz."""
    seen, size, level, digital = 0, [], [], 0
    for t in takes:
        floor = np.percentile(t.level[t.level > -98], 3) if (t.level > -98).any() else -98
        for k, p in enumerate(t.phrases):
            before = t.phrases[k - 1]["b"] if k else 0
            room = p["a"] - before
            if room < 25:
                continue
            seen += 1
            seg = t.level[max(before, p["a"] - 90): p["a"]]
            if np.percentile(seg, 60) < -88:
                digital += 1
                continue
            s = _smooth(seg, 5)
            on = (s > max(floor + 6, t.loud - 50)) & (s < t.loud - 12) & ~t.voiced[max(before, p["a"] - 90): p["a"]]
            runs = [r for r in _runs(on) if (r[1] - r[0]) * STEP >= .14 and r[1] > len(seg) - 35]
            if runs:
                a, b = max(runs, key=lambda r: r[1] - r[0])
                size.append((b - a) * STEP)
                level.append(float(np.percentile(s[a:b], 70)) - t.loud)
    if seen - digital < 4:  # la limpieza ha dejado silencio de verdad: no se sabe
        return None
    n = seen - digital
    out = {"n": n, "often": round(len(size) / n, 3)}
    if len(size) >= 3:
        out.update(time=_mid(size, 2), db=_mid(level, 1))
    return out


def _tune_habits(phrases):
    """El dibujo de sus melodías, sin guardar ninguna: cuánto repite nota, cuánto salta, cuánto adorna y por dónde sube y baja una frase."""
    kinds, orn, orn_end, shapes, spans = np.zeros(4), [], [], [], []
    for t, p in phrases:
        h = []
        for i, (a, c, b) in enumerate(p["syl"]):
            end = p["syl"][i + 1][0] if i + 1 < len(p["syl"]) else p["b"]
            inside = [n for n in p["notes"] if min(n["b"], end) - max(n["a"], a) >= 8]
            if not inside:
                continue
            big = max(inside, key=lambda n: min(n["b"], end) - max(n["a"], a))
            h.append(big["m"])
            (orn_end if i + 1 == len(p["syl"]) else orn).append(len(inside) > 1)
        for u, v in zip(h, h[1:]):
            d = abs(u - v)
            kinds[0 if d < .6 else 1 if d < 2.5 else 2 if d < 4.6 else 3] += 1
        v = np.flatnonzero(t.voiced[p["a"]:p["b"]])
        if len(h) >= 4 and len(v) > 90:
            m = t.flat[p["a"] + v]
            five = [np.median(m[(v >= v[0] + (v[-1] - v[0]) * max(0, q - .1)) & (v <= v[0] + (v[-1] - v[0]) * min(1, q + .1))]) for q in (0, .25, .5, .75, 1)]
            shapes.append(np.array(five) - np.mean(five))
            lo, hi = np.percentile(m, [10, 90])
            spans.append((hi - lo) / 2)
    if kinds.sum() < 12:
        return None
    k = kinds / kinds.sum()
    out = {"n": int(kinds.sum()), "same": round(float(k[0]), 3), "step": round(float(k[1]), 3), "third": round(float(k[2]), 3), "leap": round(float(k[3]), 3),
           "melisma": round(float(np.mean(orn)), 3) if orn else None, "melisma_end": round(float(np.mean(orn_end)), 3) if len(orn_end) >= 3 else None,
           "span": _mid(spans, 2)}
    if len(shapes) >= 6:
        out["shapes"] = _typical(np.array(shapes))
    return out


def _typical(v, k=3, turns=12):
    """Hasta tres dibujos de frase que resumen los demás: [[cinco alturas en semitonos], qué parte de las frases]."""
    k = min(k, len(v) // 3)
    pick = [int(np.argmin(((v - np.median(v, 0)) ** 2).sum(1)))]
    while len(pick) < k:
        d = np.min([((v - v[i]) ** 2).sum(1) for i in pick], axis=0)
        pick.append(int(np.argmax(np.minimum(d, np.percentile(d, 85)))))
    c = v[pick].copy()
    for _ in range(turns):
        own = np.argmin(((v[:, None] - c[None]) ** 2).sum(2), axis=1)
        c = np.array([np.median(v[own == i], 0) if (own == i).any() else c[i] for i in range(len(c))])
    n = np.bincount(own, minlength=len(c)) / len(v)
    return [[[round(float(x), 1) for x in c[i]], round(float(n[i]), 2)] for i in np.argsort(-n) if n[i] >= .12]


def _against(takes, pulses, division=4):
    """Adelanto (-) o retraso (+) de las sílabas respecto al pulso de la música, en segundos. Para saber si va con ella se miran todas las
    semicorcheas; para medir cuánto se aparta, solo las que caen en corchea: las otras las mueve el balanceo de la batería, no quien canta."""
    turn, late, size = [], [], []
    for t in takes:
        g = np.asarray(pulses.get(t.src, ()), np.float64)
        if len(g) < 8:
            continue
        fine = np.interp(np.arange((len(g) - 1) * division + 1) / division, np.arange(len(g)), g)
        at = t.at + (np.array([s[0] for p in t.phrases for s in p["syl"]]) + .5) * STEP
        at = at[(at > fine[1]) & (at < fine[-2])]
        if not len(at):
            continue
        i = np.searchsorted(fine, at)
        i = np.where(at - fine[i - 1] < fine[i] - at, i - 1, i)
        step = fine[i + 1] - fine[i]
        turn.append(np.exp(2j * np.pi * (at - fine[i]) / step))
        even = i % 2 == 0
        late.append((at - fine[i])[even])
        size.append(step)
    n = sum(len(z) for z in turn)
    if n < 30:
        return None
    # Con todo repartido al azar 'tight' es casi 0: entonces no se dice nada.
    tight, off = abs(np.concatenate(turn).mean()), np.concatenate(late)
    out = {"n": int(n), "tight": round(float(tight), 3)}
    if tight >= max(.12, 2.2 / math.sqrt(n)) and len(off) >= 15:
        out.update(lag=round(float(np.median(off)), 4), sway=round(_spread(off), 4), step=round(float(np.median(np.concatenate(size))), 4))
    return out


# ------------------------------------------------------------------------------------------------ el pulso de la música
class Hits:
    """Golpes de una música a 16 kHz: cuánto sube de pronto el espectro cada 10 ms. Vale la canción entera, con la voz puesta: mandan
    la batería y el bajo. Se le va dando a trozos, y un concierto de tres horas ocupa lo mismo que una canción."""

    def __init__(self):
        self.win = np.hanning(481)[:-1].astype(np.float32)
        self.rest, self.last, self.out = np.zeros(240, np.float32), None, [np.zeros(2)]

    def feed(self, x):
        x = np.concatenate([self.rest, np.asarray(x, np.float32)])
        n = max(0, (len(x) - 480) // HOP + 1)
        fr = np.lib.stride_tricks.sliding_window_view(x, 480)[::HOP][:n] if n else ()
        for a in range(0, n, 4000):
            m = np.log1p(3000 * (np.abs(sfft.rfft(fr[a:a + 4000] * self.win, 512, axis=1)) ** 2 / (512 * 120)) @ _bank().T)
            m = m if self.last is None else np.concatenate([self.last, m])
            self.out.append(np.maximum(0, m[2:] - m[:-2]).sum(1))  # contra dos tramas antes: un golpe tarda más de 10 ms en llegar
            self.last = m[-2:].copy()
        self.rest = x[n * HOP:].copy()

    def done(self):
        """Un byte por trama."""
        self.feed(np.zeros(240 + HOP, np.float32))
        v = np.concatenate(self.out)
        top = np.percentile(v, 99.5) if len(v) else 1.0
        return np.clip(255 * v / max(top, 1e-9), 0, 255).astype(np.uint8)


def hits(x):
    """Los golpes de una música entera."""
    ear = Hits()
    ear.feed(x)
    return ear.done()


HIT = -.0057  # s que hay entre donde hits() ve el golpe y donde empieza de verdad (medido con una batería de tiempos conocidos)


def pulse(env, low=62.0, high=190.0):
    """Segundos de cada negra, o vacío si la música no lleva un pulso claro. Primero el tempo que mejor explica todos los golpes y luego,
    por tramos de medio minuto, dónde caen. Las canciones de estudio van a tempo fijo: una recta por todos los pulsos quita el temblor."""
    o = np.asarray(env, np.float64)
    if len(o) < 800:
        return np.zeros(0)
    o = np.maximum(0, o - ndimage.uniform_filter1d(o, 61))
    o /= o.std() + 1e-9
    n = sfft.next_fast_len(2 * len(o))
    ac = sfft.irfft(np.abs(sfft.rfft(o, n)) ** 2, n)[: 1200]
    ac /= ac[0] + 1e-9
    lag = np.arange(60 / high, 60 / low, .0005) / STEP
    comb = sum(np.interp(k * lag, np.arange(len(ac)), ac) * w for k, w in ((1, 1.0), (2, .8), (3, .5), (4, .7)))
    taste = np.exp(-.5 * (np.log2(60 / (lag * STEP) / 105) / .75) ** 2)
    beat = lag[int(np.argmax(comb * taste))]
    # afina el periodo con toda la canción: energía de los golpes en esa frecuencia y sus múltiplos
    t = np.arange(len(o))
    fine = beat * (1 + np.linspace(-.012, .012, 241))
    power = np.zeros(len(fine))
    for m, w in ((1, 1.0), (2, 1.0), (4, .6)):
        for a in range(0, len(fine), 24):
            z = np.exp(-2j * np.pi * m * t[None] / fine[a:a + 24, None])
            power[a:a + 24] += w * np.abs(z @ o)
    beat = float(fine[int(np.argmax(power))])
    spots = np.arange(0, 1, .01)
    fold = lambda a, b: np.array([np.interp(np.arange(np.ceil(a / beat - p), (b - 1) / beat - p) * beat + p * beat, t, o).mean() for p in spots])
    whole = fold(0, len(o))
    first = float(spots[int(np.argmax(whole))])
    if whole.max() < .5 or whole.max() < 2.2 * max(.05, np.median(whole)):
        return np.zeros(0)
    marks = []
    for a in range(0, max(1, len(o) - 1000), 1500):  # 30 s cada 15 s: si el tempo se mueve, se ve
        b = min(len(o), a + 3000)
        f = fold(a, b)
        near = np.abs((spots - first + .5) % 1 - .5) < .12
        k = int(np.argmax(np.where(near, f, -np.inf)))
        l, c, r = f[(k - 1) % 100], f[k], f[(k + 1) % 100]
        p = spots[k] + .01 * np.clip(.5 * (l - r) / (l - 2 * c + r - 1e-9), -.5, .5)
        off = (p - first + .5) % 1 - .5
        marks.append(((a + b) / 2 / beat, off))
    x, y = np.array(marks).T
    drift = np.polyfit(x, y, 1) if len(x) >= 3 else np.array([0.0, float(np.median(y))])
    k = np.arange(np.ceil(-first), len(o) / beat - first)
    return (k + first + np.polyval(drift, k)) * beat * STEP + HIT


def measure(takes, pulses=None, heard=None):
    """takes: [{"x": voz a 16 kHz, "f0": Hz cada 10 ms (0 = sordo), "src": nº de grabación, "at": segundo en el que empieza}].
    pulses: {src: segundos de cada pulso de la música}, si se conocen. heard: {src: lo que se oyó de su música (bars.py), o vacío si es una voz sola}, de las
    grabaciones en las que «at» es de verdad: de ellas sale el ritmo. Devuelve el perfil (dict listo para JSON)."""
    ts = study(takes)
    if not ts:
        return {"format": FORMAT, "seconds": 0}
    ph = [(t, p) for t in ts for p in t.phrases if p["kind"]]
    sung, spoken = [(t, p) for t, p in ph if p["kind"] != "spoken"], [(t, p) for t, p in ph if p["kind"] == "spoken"]
    time = {k: sum(float(t.voiced[p["a"]:p["b"]].sum()) * STEP for t, p in ph if p["kind"] == k) for k in ("sung", "melodic", "spoken")}
    whole = max(1e-6, sum(time.values()))
    out = {"format": FORMAT, "seconds": round(whole, 1), "phrases": len(ph), "sources": len({t.src for t in ts}),
           "kind": {k: round(v / whole, 3) for k, v in time.items()}, "sung_seconds": round(time["sung"] + time["melodic"], 1)}
    row = sorted((t.src, t.at + p["a"] * STEP, t.at + p["b"] * STEP) for t, p in ph)
    gaps = [b[1] - a[2] for a, b in zip(row, row[1:]) if a[0] == b[0]]
    size = [(p["b"] - p["a"]) * STEP for _t, p in ph]
    if len(size) >= 4:
        lo, mid, hi = np.percentile(size, [20, 50, 80])
        out["phrase"] = {"time": round(float(mid), 2), "short": round(float(lo), 2), "long": round(float(hi), 2), "rest": _mid([g for g in gaps if .1 < g < 3], 2, 4), "n": len(size)}
    pace = {k: _pace([p for _t, p in ph if p["kind"] == k]) for k in ("sung", "melodic", "spoken")}
    a, b, c = _edges(ts)
    more = {"pace": {k: v for k, v in pace.items() if v} or None, "range": _reach(ts), "vibrato": _vibrato_of(ts), "slide": _slide_of(ts), "attack": _attack(a),
            "release": _release(b, c), "tuning": _tuning(ts), "force": _force(ph), "breath": _breaths(ts), "talk": _talk(spoken), "tunes": _tune_habits(sung),
            "pulse": _against(ts, pulses) if pulses else None, "flow": _rhythm(ts, heard) if heard else None}
    out.update({k: v for k, v in more.items() if v})
    return _finite(out)


def _rhythm(ts, heard):
    """El ritmo de sus frases (flow.py). Es un extra: si algo falla, lo demás del perfil vale igual."""
    from . import flow

    try:
        return flow.measure(ts, flow.grids(ts, heard))
    except Exception as e:  # noqa: BLE001
        print("flow: %r" % e, file=sys.stderr, flush=True)
        return None


def _finite(v):
    """Lo que no sea un número de verdad, sin saber: un NaN en el manifiesto y no habría quien abriera la voz."""
    if isinstance(v, dict):
        return {k: _finite(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [_finite(x) for x in v]
    return None if isinstance(v, float) and not math.isfinite(v) else v


def study(takes):
    """Las tomas, ya miradas: tono sin vibrato, notas, sílabas y frases con su manera de decirlas."""
    ts = [Take(t.get("x"), t["f0"], t.get("src", 0), float(t.get("at", 0.0)), t.get("level"), t.get("syl"), t.get("feat")) for t in takes
          if len(t["f0"]) >= 30 and (np.asarray(t["f0"]) > 0).sum() >= 15 and (t.get("x") is None or len(t["x"]) >= 4800)]
    by = {}
    for t in ts:
        by.setdefault(t.src, []).append(t.level[t.f0 > 0])
    loud = {k: _loud(np.concatenate(v)) for k, v in by.items()}
    for t in ts:
        t.study(loud[t.src], -75)
        for p in t.phrases:
            p["kind"] = _kind(t, p)
            if p["kind"] in ("sung", "melodic"):
                t.song[p["a"]:p["b"]] = True
    return ts


# ------------------------------------------------------------------------------------------------ desde un entrenamiento
PIECE, NORM = 3.4, (.675, .25)  # avance de los trozos de dataset.py (PER - OVERLAP) y cómo iguala el nivel de cada uno
HEARD = "%03d_golpes.npy", "%03d_compas.npz"  # lo que se oyó de cada canción al entrenar: sus golpes y, desde la 1.18, lo que hace falta para contar sus compases


def _wav16(path):
    """WAV mono de 16 kHz en coma flotante, tal como los escribe audio_io.write_wav_float."""
    import struct

    with open(path, "rb") as f:
        data = f.read()
    at, kind, bits = 12, 3, 32
    while at + 8 <= len(data):
        name, size = data[at:at + 4], struct.unpack("<I", data[at + 4:at + 8])[0]
        if name == b"fmt ":
            kind, _ch, _sr = struct.unpack("<HHI", data[at + 8:at + 16])
            bits = struct.unpack("<H", data[at + 22:at + 24])[0]
        elif name == b"data":
            raw = data[at + 8:at + 8 + size]
            return np.frombuffer(raw, np.float32).copy() if bits == 32 else np.frombuffer(raw, np.int16).astype(np.float32) / 32768
        at += 8 + size + size % 2
    return np.zeros(0, np.float32)


def takes_of(ds_dir, ids, where=None):
    """Las frases de un dataset ya preparado (dataset.py), otra vez enteras: los trozos «archivo_frase_trozo» van seguidos, 3,4 s cada
    uno, y a cada uno se le deshace el volumen que se le puso. El tono es el que ya se sacó para entrenar: no se calcula nada dos veces.
    where: {(archivo, frase): (nº de audio, segundo en el que empieza)}, si se sabe de dónde salió cada una."""
    import os

    groups = {}
    for pid in ids:
        part = pid.split("_")
        if len(part) == 3 and all(x.isdigit() for x in part):
            groups.setdefault((int(part[0]), int(part[1])), []).append((int(part[2]), pid))
    out, step = [], int(round(PIECE / STEP))
    for key in sorted(groups):
        x, f, h, last = [], [], [], None
        for k, pid in sorted(groups[key]):
            wav, f0 = os.path.join(ds_dir, "1_16k", pid + ".wav"), os.path.join(ds_dir, "2b_f0nsf", pid + ".npy")
            if not (os.path.isfile(wav) and os.path.isfile(f0)):
                continue
            y, g = _wav16(wav), np.load(f0, allow_pickle=False)
            top = float(np.abs(y).max()) if len(y) else 0.0
            peak = (top - NORM[0]) / NORM[1]
            y = y / (NORM[0] / peak + NORM[1]) if peak > 1e-3 else y
            more = os.path.join(ds_dir, "3_feature768", pid + ".npy")
            z = np.load(more, allow_pickle=False) if _sounds() and os.path.isfile(more) else None
            if last is not None and k != last + 1:  # falta un trozo en medio (saturado): son dos tomas
                out.append(_join(x, f, h, key, where, len(out)))
                x, f, h = [], [], []
            elif x:
                x[-1], f[-1], h[-1] = x[-1][: step * HOP], f[-1][:step], None if h[-1] is None else h[-1][: step // 2]
            x.append(y)
            f.append(g)
            h.append(z)
            last = k
        if x:
            out.append(_join(x, f, h, key, where, len(out)))
    return out


def _join(x, f, h, key, where, n):
    feat = None
    if all(z is not None for z in h):  # HuBERT da una trama menos por trozo: se repite la última para que no se descoloquen
        feat = np.concatenate([np.pad(z, ((0, max(0, len(y) // 320 - len(z))), (0, 0)), mode="edge")[: len(y) // 320] for z, y in zip(h, x)])
    f = [np.pad(g, (0, max(0, len(y) // HOP - len(g))))[: len(y) // HOP + (i + 1 == len(x))] for i, (y, g) in enumerate(zip(x, f))]
    src, at = (where or {}).get(key, (-1 - key[0] if where else key[0], 30.0 * n))  # sin apuntar: que no caiga en la canción que lleva ese número
    return {"x": np.concatenate(x), "f0": np.concatenate(f), "src": src, "at": at, "feat": feat}


def places(run_dir, report):
    """De qué audio y de qué segundo salió cada frase del dataset, los pulsos de cada canción y lo que hace falta para contarla, si el entrenamiento lo apuntó
    (autovoice.py). Devuelve (where, pulses, heard) para takes_of() y measure(); vacíos si no se sabe."""
    import os

    from . import bars

    folder, where, pulses, heard, names = os.path.join(run_dir, "auto"), {}, {}, {}, {}
    try:
        if not os.path.isdir(folder):  # entrenada a mano: cada archivo es una grabación seguida
            where = {tuple(int(v) for v in name.split("_")): (int(name.split("_")[0]), start) for name, start in (report.get("chunks") or {}).items()}
            return where, {}, {v[0]: {} for v in where.values()}
        state = _json(os.path.join(run_dir, "auto.json")) or {}
        now = state.get("selection") or {}
        if ((state.get("dataset") or {}).get("selection") or now).get("key") != now.get("key"):  # se eligieron otras frases y aún no se ha entrenado con ellas
            return {}, {}, {}
        chunks, spots = report.get("chunks"), _json(os.path.join(folder, "elegidas", "mapa.json"))
        if not chunks or not spots:
            chunks, spots = _traced(run_dir)
        for name, start in chunks.items():
            fi, ci = (int(v) for v in name.split("_"))
            own = [q for q in spots if q[0] == fi and q[1] - .3 <= start <= q[1] + q[4]]
            if own:
                q = max(own, key=lambda q: q[1])
                where[fi, ci] = q[2], q[3] + start - q[1]
        names = {s.get("n"): (s.get("title"), re.split(r"[\\/]", str(s.get("path")))[-1]) for s in state.get("sources", []) + state.get("parked", [])}
    except (AttributeError, IndexError, KeyError, OSError, TypeError, ValueError):
        return where, {}, {}
    for src in {v[0] for v in where.values()}:
        ear = heard[src] = {"bpm": next((v for v in map(bars.tempo_in_name, names.get(src, ())) if v), None)}
        for name in HEARD:
            try:
                with open(os.path.join(folder, "niveles", name % src), "rb") as f:
                    got = np.load(f, allow_pickle=False)
                    ear.update({"env": got} if isinstance(got, np.ndarray) else {k: got[k] for k in got.files})
            except (EOFError, KeyError, OSError, ValueError, zipfile.BadZipFile):  # no lleva música, o el archivo está a medias por un apagón: sin él, y lo demás igual
                continue
        try:
            pulses[src] = pulse(ear["env"])
        except (KeyError, IndexError, TypeError, ValueError):  # una voz sola, o golpes que no se entienden
            continue
    return where, {k: v for k, v in pulses.items() if len(v)}, heard


def _json(path):
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def _traced(run_dir):
    """Las voces de la 1.14 y la 1.15 no apuntaban de dónde salía cada frase, pero en su carpeta sigue todo lo que hizo falta para juntarlas: las medidas y el audio
    de cada una (frases/ y limpias/) y los archivos que quedaron (elegidas/), por orden y con un silencio exacto detrás de cada frase. Se mira cuál es cada una.
    Devuelve lo mismo que se apunta ahora: ({trozo del dataset: segundo de su archivo}, [archivo, segundo, canción, segundo de la canción, duración]); vacíos si
    algo no casa: vale más no saberlo que ponerla en otro sitio."""
    import os

    from . import dataset, pick
    from .audio_io import read_wav
    from .wavstream import WavReader

    folder, state = os.path.join(run_dir, "auto"), _json(os.path.join(run_dir, "auto.json")) or {}
    files = ((state.get("dataset") or {}).get("selection") or state.get("selection") or {}).get("files") or []
    rate = int(str((_json(os.path.join(run_dir, "dataset", "dataset.json")) or {}).get("sample_rate", "40k"))[:-1]) * 1000
    pool = []
    for name in (f for f in os.listdir(os.path.join(folder, "frases")) if f.endswith(".json")):
        pool += [(p["src"], p["start"], p["len"], p["block"], p["at"]) for p in (_json(os.path.join(folder, "frases", name)) or {}).get("phrases", []) if p.get("len")]
    pool.sort()

    def is_it(piece, phrase):
        """Si lo que suena ahí es esa frase, tenga el volumen que tenga."""
        src, _start, size, block, at = phrase
        with WavReader(os.path.join(folder, "limpias", "%03d_b%04d.wav" % (src, block))) as r:
            y = r.read(at, size)[:, 0]
        return len(y) == len(piece) and float(piece @ y) > .99 * float(np.linalg.norm(piece) * np.linalg.norm(y))

    chunks, spots, made, k = {}, [], set(), 0
    for fi, path in enumerate(files):
        x, sr = read_wav(os.path.join(folder, "elegidas", re.split(r"[\\/]", path)[-1]))
        x = x.mean(axis=1) if x.ndim == 2 else x
        gap, at = int(pick.SILENCE * sr), 0
        while at < len(x):
            fits = lambda q: at + q[2] + gap <= len(x) and not x[at + q[2]: at + q[2] + gap].any() and is_it(x[at: at + q[2]], q)
            j = next((j for j in range(k, len(pool)) if fits(pool[j])), None)
            if j is None:
                return {}, []
            src, start, size = pool[j][:3]
            spots.append([fi, at / sr, src, start, size / sr])
            at, k = at + size + gap, j + 1
        for ci, (a, b, loud) in enumerate(dataset.split_on_silence(dataset.resample(x, sr, rate), rate)):
            if loud >= dataset.MIN_SOUND:
                chunks["%d_%d" % (fi, ci)] = a / rate
                made |= {"%03d_%03d_%02d.wav" % (fi, ci, i) for i in range(len(dataset.pieces_of(b - a, rate)))}
    have = {f for f in os.listdir(os.path.join(run_dir, "dataset", "1_16k")) if f[0].isdigit()}
    return (chunks, spots) if have and have <= made else ({}, [])  # si no, las frases son de otra vez que se eligieron


# ------------------------------------------------------------------------------------------------ del perfil a la canción
# Cuántas veces hay que haber visto algo para fiarse a medias. Con el doble, dos tercios; con pocas, manda la regla del género.
HALF = {"vibrato": 8, "slide": 12, "attack": 8, "release": 8, "tuning": 15, "force": 6, "breath": 8, "pulse": 60, "talk": 4, "pace": 40, "tunes": 40,
        "range": 20.0}
OFF_MOST, STILL_MOST, LAG_MOST, SWAY_MOST = .08, .07, .045, .03   # tope de lo que se le copia de desafinar y temblar (semitonos) y de irse del pulso (s)
HARD, ALIVE = .6, .45   # desde dónde el corrector es parte de su sonido, y lo más que se le pone a quien canta sin él
# Estilo de una canción sin género, por si no se da ninguno.
PLAIN = {"glide": .3, "vibrato": .3, "tune": .3, "energy": .6, "breath": .4, "loose": .2}


def rules(style):
    """Lo que hacen hoy las reglas fijas de expression.py con ese estilo, dicho en las mismas unidades que el perfil."""
    e, l = style["energy"], style["loose"]
    return {"off": .04 + .06 * l, "still": .05, "apart": 2.4, "fade": 0.0, "lift": .15, "air": .35 + style["breath"], "air_time": .35, "air_db": -34 + 8 * style["breath"],
            "talk_span": .65 + .78 * e, "talk_drop": 1.5, "talk_close": 2.1, "talk_move": 5.0, "lag": .005, "sway": .015}


# Cuánto corrector se oye: lo que se apartan las notas de la escala, lo que tiemblan y lo que tardan los pasos, para cada valor de
# Style.tune. Sale de pasar por retune() las curvas de cantantes de verdad, con el suelo de lo que
# distingue RMVPE.
TUNED = {"tune": [0, .2, .4, .6, .75, .85, .95, 1.0], "off": [.190, .105, .050, .032, .024, .020, .017, .015], "still": [.110, .105, .090, .070, .048, .034, .018, .014],
         "time": [.076, .072, .064, .048, .032, .024, .020, .018]}


def heard_tune(p):
    """Corrector de afinación que ya se oye en sus grabaciones (0..1), o None si no se puede saber."""
    t, s = p.get("tuning") or {}, p.get("slide") or {}
    if (t.get("n") or 0) < 12 or t.get("off") is None:
        return None
    grid = np.linspace(0, 1, 101)
    cost = np.zeros(101)
    for key, x, weight in (("off", t.get("off"), 1.0), ("still", t.get("still"), .7), ("time", s.get("time"), .7)):
        if x and x > 0:
            cost += weight * np.log(np.interp(grid, TUNED["tune"], TUNED[key]) / x) ** 2
    return round(float(grid[int(cost.argmin())]), 2)


def told(perfil):
    """El perfil con lo mismo dicho en palabras («words»): es lo que se enseña en la ficha de la voz."""
    from . import flow

    return dict(perfil, words=aplicar(perfil)["why"] + flow.words(perfil.get("flow")))


def aplicar(perfil, style=None, asked=()):
    """Cómo tiene que cantar esta voz una canción de estilo `style` (los seis números de SingStyle que pone el género).
    asked: lo que la persona ha pedido con palabras o botones («tune», «vibrato»...): eso manda sobre el perfil.
    Devuelve {"style", "own", "register", "rate", "delivery", "shapes", "trust", "why"}: los dos primeros son para expression.py; los cuatro
    siguientes dicen lo que hace la misma cuenta en services/song (flowFor y registerFor). Con el perfil vacío, todo se queda como está."""
    try:
        return _apply(perfil, style, asked)
    except (ArithmeticError, AttributeError, IndexError, KeyError, TypeError, ValueError):  # una voz de otra persona puede traer cualquier cosa: se canta como siempre
        return _apply(None, style, asked)


def _apply(perfil, style, asked):
    style = dict(PLAIN, **(style or {}))
    p, rule = perfil or {}, rules(style)
    out = {"style": style, "own": None, "register": None, "rate": None, "delivery": None, "shapes": None, "trust": {}, "why": []}
    if not p.get("seconds"):
        return out
    own, trust, say = {"trust": {}}, out["trust"], out["why"].append
    part = lambda k: p.get(k) or {}

    def weight(key, n):
        w = n / (n + HALF[key]) if n else 0.0
        trust[key] = round(w, 2)
        return w

    def put(name, value, w):
        """Lo suyo y lo de la regla, según lo visto."""
        if value is not None and w > 0:
            own[name] = round(float(w * value + (1 - w) * rule[name]), 4)

    # Las cuatro cosas que se copian de casos suyos, y cuántas veces se copian en vez de tirar de la regla.
    for name, key, n in (("longs", "vibrato", part("vibrato").get("longs")), ("slides", "slide", part("slide").get("n")), ("starts", "attack", part("attack").get("n")), ("ends", "release", part("release").get("n"))):
        rows = part(key).get("like")
        if rows and n:
            own[name], own["trust"][name] = rows, round(weight(key, n), 2)
    x = part("release").get("wave") or {}
    if x.get("like") and x.get("n"):
        own["sinks"], own["trust"]["sinks"] = x["like"], round(x["n"] / (x["n"] + HALF["release"]), 2)
    x = part("tuning")
    w = weight("tuning", x.get("n", 0))
    # Se copia su manera, no sus fallos: desafinar tanto como cantando sin música no le hace ningún favor.
    put("off", min(x.get("off") or OFF_MOST, OFF_MOST), w)
    put("still", min(x.get("still") or STILL_MOST, STILL_MOST), w)
    x = part("force")
    w = weight("force", x.get("n", 0))
    for name in ("apart", "fade", "lift"):
        put(name, x.get(name), w)
    x = part("breath")
    w = weight("breath", x.get("n", 0))
    put("air", x.get("often"), w)
    put("air_time", x.get("time"), w)
    put("air_db", x.get("db"), w)
    x = part("talk")
    w = weight("talk", x.get("n", 0))
    for name, key in (("talk_span", "span"), ("talk_drop", "drop"), ("talk_close", "close"), ("talk_move", "move")):
        put(name, x.get(key), w)
    x = part("pulse")
    if "lag" in x:
        w = weight("pulse", x["n"])
        put("lag", float(np.clip(x["lag"], -LAG_MOST, LAG_MOST)), w)
        put("sway", min(x["sway"], SWAY_MOST), w)

    # El corrector. Si en sus canciones ya se oye uno duro, ese es su sonido. Si canta sin él, se afina como mucho hasta ALIVE: las notas quedan en
    # su sitio y sus pasos y sus ataques se siguen oyendo. Con el valor de siempre en el trap (0,85) no quedaría nada de su manera.
    heard = heard_tune(p)
    if "tune" in asked:  # lo ha elegido: ni el que ya se oía en sus grabaciones ni sus vaivenes se ponen por delante
        own["firm"] = round(float(np.clip((style["tune"] - .35) / .65, 0, 1)), 3)
        if heard is not None and heard - style["tune"] > .3:  # sus pasos y su afinación llevan ese corrector dentro: para mucho menos, no valen
            for k in ("slides", "off", "still"):
                own.pop(k, None)
    elif heard is not None:
        own["tune"], w = heard, trust.get("tuning", 0.0)
        style["tune"] = round(w * (heard if heard >= HARD else min(style["tune"], ALIVE)) + (1 - w) * style["tune"], 3)
    if "vibrato" in asked:  # lo ha pedido con palabras: manda eso
        own.pop("longs", None)
    out["own"] = own if len(own) > 1 else None

    # Registro: donde de verdad canta. Hablando no se sabe: ahí se queda la regla de siempre (registerFor).
    r = part("range")
    if r.get("seconds", 0) >= 8:
        w = weight("range", r["seconds"])
        top, bottom = r.get("top") or r["high"], r.get("bottom") or r["low"]
        hi, lo = max(top, r["high"]), min(max(bottom, r["low"] - 2), r["from"] - 1)
        if hi - lo < 10:  # casi no se mueve: un poco de sitio por arriba para que el estribillo suba
            hi = lo + 10
        chorus = min(r["to"] + .5, hi - 4)
        verse = min(max(r["from"] + .35 * (r["to"] - r["from"]), lo + 3), chorus - 1.5)
        out["register"] = {"lo": int(round(lo)), "hi": int(round(hi)), "verse": round(verse, 1), "chorus": round(chorus, 1), "spoken": round((part("talk").get("mid") or verse - 2), 1), "weight": round(w, 2)}
    elif part("talk").get("mid"):
        out["register"] = {"spoken": part("talk")["mid"], "weight": round(trust.get("talk", 0.0), 2)}
    pace = part("pace")
    rate = {k: [v["rate"], v["fast"], round(weight("pace", v["n"]), 2)] for k, v in pace.items()}
    out["rate"] = rate or None
    kind = p.get("kind") or {}
    if p["seconds"] >= 40:
        if kind.get("spoken", 0) >= .75:
            out["delivery"] = "spoken"
        elif kind.get("spoken", 0) <= .15:
            out["delivery"] = "melodic" if kind.get("melodic", 0) > kind.get("sung", 0) else "sung"
    t = part("tunes")
    if t.get("shapes") and weight("tunes", t["n"]) > .5:
        out["shapes"] = t["shapes"]

    # En palabras, para la ficha de la voz.
    number = lambda x: ("%.1f" % x).replace(".", ",")
    spoken = pace.get("spoken") or {}
    if kind.get("spoken", 0) >= .5 and spoken.get("n", 0) >= 60:
        say("Rapea %s: %s sílabas por segundo." % ("deprisa" if spoken["rate"] >= 6 else "pausado" if spoken["rate"] <= 4.3 else "a buen paso", number(spoken["rate"])))
    if r.get("seconds", 0) >= 8:
        say("Donde más canta: de %s a %s. La nota larga más aguda: %s." % tuple(note_name(x) for x in (r["from"], r["to"], r.get("top") or r["high"])))
    v = part("vibrato")
    if "depth" in v and v["often"] >= .25:
        say("Pone vibrato en %s notas largas%s: %s ondas por segundo." % ("casi todas las" if v["often"] >= .85 else "la mitad de las" if .45 <= v["often"] < .55 else "%d de cada 10" % round(10 * v["often"]),
                                                                       ", marcado" if v["depth"] >= .75 else ", suave" if v["depth"] < .35 else "", number(v["rate"])))
    elif v.get("longs", 0) >= 6:
        say("Deja las notas largas rectas, casi sin vibrato.")
    if part("slide").get("n", 0) >= 10:
        how = part("slide")["time"]
        say("Pasa de una nota a otra casi de golpe." if how < .035 else "Pasa de una nota a otra con soltura." if how < .075 else "Arrastra el paso de una nota a otra.")
    if heard is not None:
        say("Lleva el corrector de tono muy marcado." if heard >= .75 else "Lleva algo de corrector de tono." if heard >= .4 else "Afina natural, sin corrector de tono.")
    a, e = part("attack"), part("release")
    if a.get("n", 0) >= 10 and a["often"] >= .3:
        say("Coge muchas notas desde un poco más abajo.")
    if e.get("n", 0) >= 10 and e["often"] >= .3:
        say("Deja caer el final de muchas notas.")
    return out


def note_name(midi):
    n = int(round(midi))
    return ("Do", "Do#", "Re", "Mib", "Mi", "Fa", "Fa#", "Sol", "Lab", "La", "Sib", "Si")[n % 12] + str(n // 12 - 1)
