"""El compás: dónde cae cada pulso de una canción y, sobre todo, cuál de los pulsos es el «uno». Con la música entera o con la voz sola.

Solo cuentas sobre la señal (NumPy y SciPy). Lo que dice cada compás suelto engaña (un acorde que se adelanta, un relleno de batería), pero en una canción
hay cien: se suma lo que dicen todos y, si no queda claro, no se dice. Un «uno» equivocado estropea más que no saberlo.
"""
import re

import numpy as np
import scipy.fft as sfft
from scipy import ndimage

from . import manner

SR, HOP, STEP = manner.SR, manner.HOP, manner.STEP
LOW, HIGH = 80.0, 160.0   # siempre se cuenta entre estos dos: a 70 y a 140 se oye lo mismo, y así todas las canciones se cuentan igual
SLOW = 10                 # tramas de 10 ms por cada trama lenta (acordes, bajo y timbre): 0,1 s
WIN = 4096                # ventana de los acordes y del bajo: 0,26 s
BANDS = (1, 5), (5, 17), (48, 130), (160, 250)   # casillas de 31 Hz: bombo y 808, cuerpo de la caja, chasquido de la caja y platillos


class Grid:
    """La rejilla de una canción."""

    def __init__(self, beats, num=4, one=None, sure=0.0, by="music"):
        self.beats, self.num, self.one, self.sure, self.by = np.asarray(beats, np.float64), int(num), one, float(sure), by
        self.bpm = max(LOW, float(60 / np.median(np.diff(self.beats))))

    def step(self, t, div):
        """Paso (con decimales) en el que cae el segundo t, contado desde un «uno». div: pasos por pulso (4 semicorcheas, 3 tresillos)."""
        b, k = self.beats, np.arange(len(self.beats))
        t = np.asarray(t, np.float64)
        at = np.interp(t, b, k)
        at = np.where(t < b[0], (t - b[0]) / (b[1] - b[0]), np.where(t > b[-1], k[-1] + (t - b[-1]) / (b[-1] - b[-2]), at))
        out = (at - (self.one or 0)) * div
        return float(out) if out.ndim == 0 else out


class Ear:
    """Lo que hay que oír de una canción para contarla, dándosela a trozos (mono, 16 kHz)."""

    def __init__(self):
        self.hits = manner.Hits()
        self.win, self.wide = np.hanning(481)[:-1].astype(np.float32), np.hanning(WIN + 1)[:-1].astype(np.float32)
        self.rest, self.last, self.long, self.part = np.zeros(240, np.float32), None, np.zeros(WIN // 2, np.float32), np.zeros((0, 26), np.float32)
        self.quick, self.tone, self.chroma, self.deep = [np.zeros((2, 4), np.float16)], [], [], []
        f = np.arange(WIN // 2 + 1) * SR / WIN
        use = np.flatnonzero((f > 130) & (f < 2000))
        self.notes = np.zeros((len(f), 12), np.float32)
        self.notes[use, np.round(69 + 12 * np.log2(f[use] / 440)).astype(int) % 12] = 1

    def feed(self, x):
        x = np.asarray(x, np.float32)
        self.hits.feed(x)
        y = np.concatenate([self.rest, x])
        n = max(0, (len(y) - 480) // HOP + 1)
        fr = np.lib.stride_tricks.sliding_window_view(y, 480)[::HOP][:n] if n else ()
        for a in range(0, n, 4000):
            p = np.abs(sfft.rfft(fr[a:a + 4000] * self.win, 512, axis=1)) ** 2 / (512 * 120)
            t = np.concatenate([self.part, np.log1p(3000 * p @ manner._bank().T)])
            k = len(t) // SLOW * SLOW
            self.tone.append(t[:k].reshape(-1, SLOW, 26).mean(1).astype(np.float16))
            self.part = t[k:]
            b = np.log1p(3000 * np.stack([p[:, i:j].mean(1) for i, j in BANDS], 1))
            b = b if self.last is None else np.concatenate([self.last, b])
            self.quick.append(np.maximum(0, b[2:] - b[:-2]).astype(np.float16))
            self.last = b[-2:].copy()
        self.rest = y[n * HOP:].copy()
        z = np.concatenate([self.long, x])
        n = max(0, (len(z) - WIN) // (SLOW * HOP) + 1)
        fr = np.lib.stride_tricks.sliding_window_view(z, WIN)[::SLOW * HOP][:n] if n else ()
        for a in range(0, n, 256):
            p = np.sqrt(np.abs(sfft.rfft(fr[a:a + 256] * self.wide, axis=1)) / WIN)
            self.chroma.append((p @ self.notes).astype(np.float16))
            self.deep.append(p[:, 8:66].astype(np.float16))
        self.long = z[n * SLOW * HOP:].copy()

    def done(self):
        """Matrices pequeñas (un byte por casilla), para guardar con np.savez."""
        self.feed(np.zeros(WIN // 2 + SLOW * HOP, np.float32))
        env = self.hits.done()
        k = len(env) // SLOW

        def small(v, n, top=99.9):
            v = np.concatenate(v)[:n].astype(np.float32) if v else np.zeros((0, 1), np.float32)
            return np.clip(255 * v / max(float(np.percentile(v, top)) if v.size else 1, 1e-6), 0, 255).astype(np.uint8)
        return {"env": env, "quick": small(self.quick, len(env), 99.8), "tone": small(self.tone, k), "chroma": small(self.chroma, k), "deep": small(self.deep, k)}


# ------------------------------------------------------------------------------------------------ el pulso
# Cuánto cuenta que haya golpes cada compás de cuatro, cada dos pulsos, cada pulso, cada corchea, cada tresillo y cada semicorchea.
RATES = (.25, 2.26), (.5, 3.0), (1, -.44), (2, 2.64), (3, 2.32), (4, 3.77)
BLOCK = 250               # tramas de cada trozo en el que se mira si sigue a tempo: 2,5 s


def _clean(env):
    """Los golpes sin el fondo, con la misma fuerza en todas las canciones."""
    o = np.asarray(env, np.float64)
    o = np.maximum(0, o - ndimage.uniform_filter1d(o, 61))
    return o / (o.std() + 1e-9)


def _tempo(o, size=4000):
    """Pulsos por segundo, y cuánto le saca a cualquier otro tempo. Se mira por ventanas de 40 s: un corte en medio de la canción no estorba."""
    o = np.pad(o, (0, max(0, size - len(o))))
    n, w, spec = 4 * size, np.hanning(size), 0
    for a in range(0, len(o) - size + 1, size // 2):
        x = o[a:a + size]
        spec = spec + np.abs(sfft.rfft((x - x.mean()) * w, n))
    spec = spec / (w.sum() * ((len(o) - size) // (size // 2) + 1))
    f = np.exp(np.arange(np.log(LOW / 60), np.log(HIGH / 60), .0004))
    s = sum(10 * w * np.interp(m * f * n * STEP, np.arange(len(spec)), spec) for m, w in RATES)
    k = int(np.argmax(s))
    far = np.abs(np.log(f / f[k])) > .02
    far &= np.abs(np.abs(np.log(f / f[k])) - np.log(2)) > .02
    best = float(f[k]) if f[k] * 60 < HIGH - .4 else float(f[k]) / 2  # a 160 justos, 80
    return best, float(s[k] - s[far].max()), float(s[k])


class _Line:
    """Segundo en el que cae cada pulso: una recta por toda la canción, más lo poco que se vaya de ella. div: en cuántas partes se divide el pulso (4 o 3)."""

    def __init__(self, o, f):
        n = len(o) // BLOCK
        c, best = (np.arange(n) + .5) * BLOCK * STEP, {}
        near = np.hanning(11)[1:-1]
        away = near * (np.arange(9) != 4)
        for m in (4, 3, 2, 1):
            z = ((o[: n * BLOCK] - o.mean()) * np.exp(-2j * np.pi * m * f * STEP * np.arange(n * BLOCK))).reshape(n, BLOCK).mean(1)
            d = np.linspace(-.012, .012, 2401) * f
            d = float(d[int(np.argmax(np.abs(np.exp(-2j * np.pi * m * d[:, None] * c[None]) @ z)))])
            z = z * np.exp(-2j * np.pi * m * d * c)
            # ¿Cae donde dicen los trozos de los lados? Con pulso, casi siempre; sin él, al azar.
            side = np.convolve(z, away, "same")
            own = float((z * np.conj(side) / (np.abs(side) + 1e-9)).real.sum() / (np.abs(z).sum() + 1e-9))
            best[m] = own * float(np.abs(z).mean()), own, d, np.convolve(z, near, "same")
        self.div = 3 if best[3][0] > max(best[4][0], .8 * best[2][0]) else 4
        m = 3 if self.div == 3 else 4 if best[4][0] > .5 * best[2][0] else 2
        self.hold = max(best[m][1], best[2][1], best[1][1])  # lo que aguanta el pulso (0..1)
        _, _, d, z = best[m]
        turn = np.unwrap(np.angle(z)) / (2 * np.pi * m)
        w = np.abs(z)
        good = w > .25 * np.percentile(w, 90)
        turn = np.interp(c, c[good], turn[good])
        self.f, self.c, self.u, self.best = f + d, c, (f + d) * c + turn, best

    def __call__(self, u):
        u, c, v = np.asarray(u, np.float64), self.c, self.u
        return np.where(u < v[0], c[0] + (u - v[0]) / self.f, np.where(u > v[-1], c[-1] + (u - v[-1]) / self.f, np.interp(u, v, c)))

    def at(self, t):
        t, c, v = np.asarray(t, np.float64), self.c, self.u
        return np.where(t < c[0], v[0] + (t - c[0]) * self.f, np.where(t > c[-1], v[-1] + (t - c[-1]) * self.f, np.interp(t, c, v)))


# ------------------------------------------------------------------------------------------------ el «uno»
# Qué se mira en cada sitio del compás y cuánto cuenta. Ajustado con canciones de uno conocido, de todos los géneros que hace SURGE y de otros:
# cambia el acorde (lo de 1, 2 y 4 pulsos antes contra lo de después), cambia el bajo, entra el bombo, la caja (que en el uno suele callar) y el golpe.
CUES = {"chord1": 1.5, "chord2": 2.0, "chord4": 1.5, "bass1": .9, "bass2": 1.8, "kick": 1.7, "snare": -.7, "hit": 1.6}


def _spans(v, a, b):
    """Media de una medida lenta entre los segundos a y b."""
    c = np.concatenate([np.zeros((1, v.shape[1])), np.cumsum(v, 0, dtype=np.float64)])
    i = np.clip(np.round(a / (SLOW * STEP)).astype(int), 0, len(v) - 1)
    j = np.clip(np.round(b / (SLOW * STEP)).astype(int), i + 1, len(v))
    return (c[j] - c[i]) / (j - i)[:, None]


def _turn(v, t, k):
    """Cuánto cambia una medida en cada instante: los k segundos de antes contra los k de después (0..1)."""
    a, b = _spans(v, t - .96 * k, t - .04 * k), _spans(v, t + .04 * k, t + .96 * k)
    return 1 - (a * b).sum(1) / (np.linalg.norm(a, axis=1) * np.linalg.norm(b, axis=1) + 1e-9)


def _cues(heard, t, beat):
    """Lo que dice cada pista en los instantes t, en desviaciones de lo normal en esa canción [t, pistas]."""
    chroma, deep = np.asarray(heard["chroma"], np.float32), np.asarray(heard["deep"], np.float32)
    chroma = chroma - .5 * chroma.mean(0)
    i = np.clip(np.round(t / STEP).astype(int), 2, len(heard["quick"]) - 3)
    top = lambda v: np.max([v[i + k] for k in (-2, -1, 0, 1, 2)], 0).astype(np.float64)
    quick = np.asarray(heard["quick"])
    out = np.stack([_turn(chroma, t, beat), _turn(chroma, t, 2 * beat), _turn(chroma, t, 4 * beat), _turn(deep, t, beat), _turn(deep, t, 2 * beat),
                    top(quick[:, 0]), top(quick[:, 2]), top(np.asarray(heard["env"]))], 1)
    out = np.minimum(out, np.percentile(out, 97, axis=0))
    return (out - out.mean(0)) / (out.std(0) + 1e-9)


def _bar(say, size):
    """De unos votos [instantes, pistas]: lo que suma cada sitio de un compás de `size` partes, con toda la canción y por cuartos."""
    n = len(say) // size
    say = say[: n * size].reshape(n, size, -1)
    vote = lambda v: np.clip(v.mean(0), -1.5, 1.5) @ np.array(list(CUES.values()))
    return vote(say), [vote(say[i * n // 4:(i + 1) * n // 4]) for i in range(4)] if n >= 8 else []


def grid(heard, onsets=None):
    """La rejilla de una canción con su música, o None si no lleva un pulso claro. heard: lo que da Ear.done(), o un dict solo con «env»."""
    env = np.asarray(heard["env"])
    if len(env) < 1500:
        return None
    o = _clean(env)
    f, gap, _top = _tempo(o)
    line = _Line(o, f)
    if line.hold < .72:
        return None
    end, div, beat = len(env) * STEP, line.div, 1 / line.f
    k = np.arange(int(np.ceil(line.at(.3) * div)), int(line.at(end - .3) * div) + 1)
    t = line(k / div)
    num, one, sure = 4, None, 0.0
    if "chroma" in heard and len(heard["chroma"]) > 40:
        say = _cues(heard, t, beat)
        (whole, parts), (three, parts3) = _bar(say, 4 * div), _bar(say, 3 * div)
        if three.max() > whole.max() + .5:
            num, whole, parts = 3, three, parts3
        best = int(np.argmax(whole))
        p = np.exp(1.25 * (whole - whole[best]))
        same = np.mean([int(np.argmax(v)) == best for v in parts]) if parts else .5
        sure = float(1 / p.sum()) * (.4 + .6 * same)
        first = best
        one = 0 if sure >= .55 else None
    else:  # voces de antes: solo se guardaron los golpes, y con ellos se sabe dónde cae el pulso, no cuál es el uno
        hit = np.interp(t, np.arange(len(env)) * STEP, o)
        n = len(hit) // div
        first = int(np.argmax(hit[: n * div].reshape(n, div).mean(0)))
    j = np.arange(-(first // div), (len(k) - 1 - first) // div + 1) * div + first + k[0]   # todos los pulsos, desde el principio
    beats = line(j / div)
    # y al milímetro: donde de verdad suenan los golpes de esos pulsos
    near = np.arange(-5, 6) * STEP
    fold = np.array([np.interp(beats + d, np.arange(len(o)) * STEP, o).mean() for d in near])
    i = int(np.clip(np.argmax(fold), 1, len(near) - 2))
    l, c, r = fold[i - 1:i + 2]
    beats = beats + near[i] + STEP * float(np.clip(.5 * (l - r) / (l - 2 * c + r - 1e-9), -.5, .5)) + manner.HIT
    return Grid(beats, num, None if one is None else (first // div) % num, sure)


def grid_by_voice(onsets, weights=None, hint=None):
    """La rejilla con la voz sola: el tempo que mejor junta las entradas de las sílabas, si las dos mitades dicen lo mismo."""
    t = np.sort(np.asarray(onsets, np.float64))
    if len(t) < 40:
        return None

    def best(t, f):
        z = {m: np.abs(np.exp(2j * np.pi * m * f[:, None] * t[None]).mean(1)) for m in (1, 2, 3, 4)}
        return np.maximum(z[4], z[3]) + .6 * z[2] + .4 * z[1]

    f = np.arange(LOW / 60, HIGH / 60, min(.0005, .1 / (t[-1] - t[0])))
    s = best(t, f)
    if hint:
        h = float(hint)
        while h < LOW:
            h *= 2
        while h >= HIGH:
            h /= 2
        s = np.where(np.abs(f * 60 / h - 1) < .012, s * 1.5, s)
    k = int(np.argmax(s))
    halves = [f[int(np.argmax(best(x, f)))] for x in (t[: len(t) // 2], t[len(t) // 2:])]
    if max(abs(h / f[k] - 1) for h in halves) > .01:
        return None
    phase = np.angle(np.exp(2j * np.pi * f[k] * t).mean() + 1e-12) / (2 * np.pi)
    first = np.ceil(t[0] * f[k] - phase) - 1
    n = np.arange(first, np.floor(t[-1] * f[k] - phase) + 3)
    return Grid((n + phase) / f[k], by="voice")


def tempo_in_name(name):
    """El tempo que dice el nombre de un archivo («Mi tema 140bpm.wav»), o None."""
    m = re.search(r"(?<![\d.,])(\d{2,3}(?:[.,]\d{1,2})?)[ _-]*bpm(?![a-z])|(?<![a-z])bpm[ _:=-]*(\d{2,3}(?:[.,]\d{1,2})?)(?![\d])", str(name), re.I)
    v = float((m.group(1) or m.group(2)).replace(",", ".")) if m else 0
    return v if 50 <= v <= 220 else None
