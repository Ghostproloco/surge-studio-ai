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
    """La rejilla de una canción.
    beats: segundo de cada negra, contadas entre 80 y 160 por minuto (bpm); num: cuántas hay en un compás (4 o 3); one: cuál de las primeras (0..num-1) es
    el «uno», o None si no está claro; sure: lo seguro que es (0..1); by: de dónde sale, «music» o «voice»; firm: lo seguro que es que el pulso cae ahí y no
    media vuelta más allá (0..1): con música casi siempre es 1; con la voz sola, no."""

    def __init__(self, beats, num=4, one=None, sure=0.0, by="music", firm=1.0):
        self.beats, self.num, self.one, self.sure, self.by, self.firm = np.asarray(beats, np.float64), int(num), one, float(sure), by, float(firm)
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
    """Lo que hay que oír de una canción para contarla, dándosela a trozos (mono, 16 kHz): los golpes de siempre (env, como manner.Hits), los de cada banda
    (quick), cómo suena (tone), sus acordes (chroma) y su bajo (deep). Guarda 1,5 KB por segundo: un concierto de tres horas ocupa lo que una canción."""

    def __init__(self):
        self.hits = manner.Hits()
        self.win, self.wide = np.hanning(481)[:-1].astype(np.float32), np.hanning(WIN + 1)[:-1].astype(np.float32)
        self.rest, self.last, self.long, self.part = np.zeros(240, np.float32), None, np.zeros(WIN // 2, np.float32), np.zeros((0, 26), np.float32)
        self.out = {"quick": [np.zeros((2, 4), np.float16)], "tone": [], "chroma": [], "deep": []}
        f = np.arange(WIN // 2 + 1) * SR / WIN
        use = np.flatnonzero((f > 130) & (f < 2000))
        self.notes = np.zeros((len(f), 12), np.float32)
        self.notes[use, np.round(69 + 12 * np.log2(f[use] / 440)).astype(int) % 12] = 1

    def feed(self, x):
        self.hits.feed(x)
        self._look(np.asarray(x, np.float32))

    def _look(self, x):
        put = lambda k, v: self.out[k].append(v.astype(np.float16))
        y = np.concatenate([self.rest, x])
        n = max(0, (len(y) - 480) // HOP + 1)
        fr = np.lib.stride_tricks.sliding_window_view(y, 480)[::HOP][:n] if n else ()
        for a in range(0, n, 4000):
            p = np.abs(sfft.rfft(fr[a:a + 4000] * self.win, 512, axis=1)) ** 2 / (512 * 120)
            t = np.concatenate([self.part, np.log1p(3000 * p @ manner._bank().T)])
            k = len(t) // SLOW * SLOW
            put("tone", t[:k].reshape(-1, SLOW, 26).mean(1))
            self.part = t[k:]
            b = np.log1p(3000 * np.stack([p[:, i:j].mean(1) for i, j in BANDS], 1))
            b = b if self.last is None else np.concatenate([self.last, b])
            put("quick", np.maximum(0, b[2:] - b[:-2]))
            self.last = b[-2:].copy()
        self.rest = y[n * HOP:].copy()
        z = np.concatenate([self.long, x])
        n = max(0, (len(z) - WIN) // (SLOW * HOP) + 1)
        fr = np.lib.stride_tricks.sliding_window_view(z, WIN)[::SLOW * HOP][:n] if n else ()
        for a in range(0, n, 256):
            p = np.sqrt(np.abs(sfft.rfft(fr[a:a + 256] * self.wide, axis=1)) / WIN)
            put("chroma", p @ self.notes)
            put("deep", p[:, 8:66])
        self.long = z[n * SLOW * HOP:].copy()

    def done(self):
        """Matrices pequeñas (un byte por casilla), para guardar con np.savez."""
        out = {"env": self.hits.done()}
        self._look(np.zeros(WIN // 2 + SLOW * HOP, np.float32))
        for k in list(self.out):
            v = np.concatenate(self.out.pop(k) or [np.zeros((0, 1), np.float16)])[: len(out["env"]) // (1 if k == "quick" else SLOW)]
            top = float(np.percentile(v, 99.8 if k == "quick" else 99.9)) if v.size else 0
            v = v * np.float32(255 / max(top, 1e-6))
            out[k] = np.clip(v, 0, 255, out=v).astype(np.uint8)
        return out


# ------------------------------------------------------------------------------------------------ el pulso
# Cuánto cuenta que haya golpes cada compás de cuatro, cada dos pulsos, cada pulso, cada corchea, cada tresillo y cada semicorchea.
RATES = (.25, 2.26), (.5, 3.0), (1, -.44), (2, 2.64), (3, 2.32), (4, 3.77)
BLOCK = 250               # tramas de cada trozo en el que se mira si sigue a tempo: 2,5 s


def _clean(env):
    """Los golpes sin el fondo, con la misma fuerza en todas las canciones."""
    o = np.asarray(env, np.float64)
    o = np.maximum(0, o - ndimage.uniform_filter1d(o, 61))
    return o / (o.std() + 1e-9)


def _tempos(o, rates=RATES, w=np.hanning(4000)):
    """Lo creíble que es cada tempo: (pulsos por segundo, nota). Se mira por ventanas (w) de 40 s: un corte en medio de la canción no estorba."""
    size = len(w)
    o = np.pad(o, (0, max(0, size - len(o))))
    n, spec, turns = 4 * size, 0, range(0, len(o) - size + 1, max(1, size // 2))
    for a in turns:
        x = o[a:a + size]
        spec = spec + np.abs(sfft.rfft((x - x.mean()) * w, n))
    spec = 10 * spec / (w.sum() * len(turns))
    f = np.exp(np.arange(np.log(LOW / 60), np.log(HIGH / 60), .02 / (size * STEP)))
    return f, sum(v * np.interp(m * f * n * STEP, np.arange(len(spec)), spec) for m, v in rates)


def _same(f, to, wide=.017):
    """Qué tempos son ese, o su doble o su mitad (con las orillas se pasa de 80 a 160)."""
    turn = np.log2(f / to)
    return np.abs(turn - np.round(turn)) < wide


def _best(f, s):
    """El tempo que gana y cuánto le saca a cualquier otro."""
    k = int(np.argmax(s))
    best = float(f[k]) if f[k] * 60 < HIGH - .4 else float(f[k]) / 2  # a 160 justos, 80
    return best, float(s[k] - s[~_same(f, best, .03)].max())


class _Line:
    """En qué segundo cae cada pulso: una recta por toda la canción, más lo poco que se vaya de ella. div: en cuántas partes se divide el pulso (4 o 3)."""

    def __init__(self, o, f, loose=.012):
        n = len(o) // BLOCK
        c, best = (np.arange(n) + .5) * BLOCK * STEP, {}
        near = np.hanning(11)[1:-1]
        away = near * (np.arange(9) != 4)
        loud = o[: n * BLOCK].reshape(n, BLOCK).sum(1)
        heard = loud >= .25 * np.median(loud)
        for m in (4, 3, 2, 1):
            z = ((o[: n * BLOCK] - o.mean()) * np.exp(-2j * np.pi * m * f * STEP * np.arange(n * BLOCK))).reshape(n, BLOCK).mean(1)
            size = sfft.next_fast_len(32 * n)
            d = sfft.fftfreq(size, BLOCK * STEP)
            d = float(d[int(np.argmax(np.where(np.abs(d) <= loose * m * f, np.abs(sfft.fft(z, size)), 0)))]) / m   # lo que le falta al tempo
            z = z * np.exp(-2j * np.pi * m * d * c)
            # ¿Cae donde dicen los trozos de los lados? Con pulso, casi siempre; sin él, al azar. Todos los trozos en los que suena algo cuentan igual: si no,
            # en dos canciones pegadas solo se miraría la que va a ese tempo.
            side = np.convolve(z, away, "same")
            own = float(((z * np.conj(side)).real / (np.abs(z * side) + 1e-12))[heard].mean())
            best[m] = own * float(np.abs(z).mean()), own, d, np.convolve(z, near, "same")
        self.div = 3 if best[3][0] > max(best[4][0], .8 * best[2][0]) else 4
        m = 3 if self.div == 3 else 4 if best[4][0] > .5 * best[2][0] else 2
        _, _, d, z = best[m]
        w = np.abs(z)
        self.hold = max(best[m][1], best[2][1], best[1][1])  # lo que aguanta el pulso de un trozo a otro (0..1)
        self.straight = float(abs(z.sum()) / (w.sum() + 1e-9))  # y si toda la canción va en la misma recta
        good = w >= .25 * np.percentile(w, 90)
        turn = np.unwrap(np.angle(z)) / (2 * np.pi * m)
        self.f, self.c, self.u = f + d, c, (f + d) * c + np.interp(c, c[good], turn[good])

    def __call__(self, u):
        """Segundo en el que cae el pulso u (con decimales)."""
        u, c, v = np.asarray(u, np.float64), self.c, self.u
        return np.where(u < v[0], c[0] + (u - v[0]) / self.f, np.where(u > v[-1], c[-1] + (u - v[-1]) / self.f, np.interp(u, v, c)))

    def at(self, t):
        """En qué pulso cae el segundo t."""
        t, c, v = np.asarray(t, np.float64), self.c, self.u
        return np.where(t < c[0], v[0] + (t - c[0]) * self.f, np.where(t > c[-1], v[-1] + (t - c[-1]) * self.f, np.interp(t, c, v)))

    def beats(self, phase, a, b):
        """Los pulsos que caen entre los segundos a y b, si el pulso cae en `phase` (0..1), y el número del primero."""
        n = np.arange(int(np.ceil(self.at(a) - phase)), int(np.floor(self.at(b) - phase)) + 1)
        return self(n + phase), int(n[0])


# ------------------------------------------------------------------------------------------------ el «uno»
# Qué se mira en cada sitio del compás y cuánto cuenta. Ajustado con canciones de uno conocido, de todos los géneros que hace SURGE y de otros: cambia el
# acorde (lo de 1, 2 y 4 pulsos antes contra lo de después), cambia el bajo, entra el bombo, la caja (que en el uno suele callar) y el golpe.
CUES = {"chord1": 1.4, "chord2": 1.7, "chord4": .5, "bass1": .9, "bass2": 1.8, "kick": 1.85, "snare": -.4, "hit": 1.5}
BEATS, PARTS = 1.5, .53   # que haya golpe también en los demás pulsos (los acordes se adelantan; la batería, menos), y cada parte de la canción que empieza ahí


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
    chroma, deep, quick = np.asarray(heard["chroma"], np.float32), np.asarray(heard["deep"], np.float32), np.asarray(heard["quick"])
    chroma = chroma - .5 * chroma.mean(0)
    i = np.clip(np.round(t / STEP).astype(int), 2, len(quick) - 3)
    top = lambda v: np.max([v[i + k] for k in (-2, -1, 0, 1, 2)], 0).astype(np.float64)
    out = np.stack([_turn(chroma, t, beat), _turn(chroma, t, 2 * beat), _turn(chroma, t, 4 * beat), _turn(deep, t, beat), _turn(deep, t, 2 * beat),
                    top(quick[:, 0]), top(quick[:, 2]), top(np.asarray(heard["env"]))], 1)
    out = np.minimum(out, np.percentile(out, 97, axis=0))
    return (out - out.mean(0)) / (out.std(0) + 1e-9)


def _parts(heard, t, beat, div, most=12):
    """Los cambios grandes de la canción (entra la batería, empieza el estribillo): en qué instantes de t caen. Como mucho doce, separados dos compases."""
    tone, quick = np.asarray(heard["tone"], np.float32), np.asarray(heard["quick"], np.float32)
    n = min(len(tone), len(quick) // SLOW)
    hits = np.sqrt(quick[: n * SLOW].reshape(n, SLOW, -1).mean(1))
    v = np.concatenate([(tone[:n] - tone[:n].mean(0)) / (tone[:n].std() + 1e-6), 2 * (hits - hits.mean(0)) / (hits.std() + 1e-6)], 1)
    jump = lambda k: np.sqrt(((_spans(v, t, t + k * beat) - _spans(v, t - k * beat, t)) ** 2).mean(1))
    big, sharp = jump(4), jump(.5) + jump(1) + jump(2)
    big[(t < 2 * beat) | (t > n * SLOW * STEP - 2 * beat)] = 0
    usual = np.median(big[big > 0]) if (big > 0).any() else 1.0
    least = usual + 3 * np.median(np.abs(big[big > 0] - usual)) if (big > 0).any() else 1.0
    out, left = [], big.copy()
    while len(out) < most and left.max() > least:
        i = int(np.argmax(left))
        a, b = max(0, i - 2 * div), i + 2 * div + 1
        out.append(a + int(np.argmax(sharp[a:b] * (big[a:b] > .75 * big[i]))))   # el sitio exacto: donde el corte es más limpio
        left[max(0, i - 8 * div): i + 8 * div + 1] = 0
    return np.array(out, int)


def _bar(say, parts, num, div):
    """Lo que suma cada sitio de un compás de num pulsos: con toda la canción y con cada cuarto de ella."""
    size = num * div
    n = len(say) // size
    say = say[: n * size].reshape(n, size, -1)

    def vote(v):
        v = np.clip(v.mean(0), -1.5, 1.5)
        return v @ np.array(list(CUES.values())) + BEATS * sum(np.roll(v[:, -1], -i * div) for i in range(1, num)) / (num - 1)
    return vote(say) + PARTS * np.minimum(np.bincount(parts % size, minlength=size), 5), [vote(say[i * n // 4:(i + 1) * n // 4]) for i in range(4)] if n >= 8 else []


def grid(heard, onsets=None):
    """La rejilla de una canción con su música, o None si no lleva un pulso claro. heard: lo que da Ear.done(), o un dict solo con «env».
    onsets: segundos en los que entra cada sílaba, si se saben: ayudan a dar con el uno."""
    env = np.asarray(heard["env"])
    if not 9 * BLOCK <= len(env) <= 40 * 6000:  # con menos de 23 s no se sabe nada; de 40 minutos seguidos, no es una canción
        return None
    o = _clean(env)
    line = _Line(o, _best(*_tempos(o))[0])
    if line.hold < .6:  # alguien hablando, ruido: por debajo de .5
        return None
    for half in np.array_split(o, 2):  # si en una mitad va mucho mejor otro tempo, son dos canciones pegadas, o una que cambia de ritmo
        f, s = _tempos(half / (half.std() + 1e-9))
        if s.max() - s[_same(f, line.f)].max() > 3:
            return None
    end, div = len(env) * STEP, line.div
    k = np.arange(int(np.ceil(line.at(.3) * div)), int(line.at(end - .3) * div) + 1)
    t = line(k / div)
    num, sure = 4, 0.0
    if "chroma" in heard and len(heard["chroma"]) > 40:
        say, parts = _cues(heard, t, 1 / line.f), _parts(heard, t, 1 / line.f, div)
        (whole, quarters), (three, thirds) = _bar(say, parts, 4, div), _bar(say, parts, 3, div)
        if three.max() > whole.max() + .5:
            num, whole, quarters = 3, three, thirds
        elif onsets is not None and len(onsets) > 40 and div == 4:
            whole = whole + _held(line.at(np.sort(np.asarray(onsets, np.float64))) * 4 - k[0], onsets) / 2
        first = int(np.argmax(whole))
        p = np.exp(whole - whole[first])
        p = p / p.sum()
        same = np.mean([int(np.argmax(v)) == first for v in quarters]) if quarters else 0.0
        # Lo que acierta de verdad, medido con canciones que no se usaron para ajustar: con .8, 98 de cada 100. Con menos de veinte compases, menos seguro.
        odds = 1.15 * np.clip(np.log(p[first] / (1 - p[first] + 1e-9)), -3, 5) + .76 * same + .26
        sure = float(1 / (1 + np.exp(-odds * min(1, len(k) / (20 * num * div)))))
        firm = float(p.reshape(num, div)[:, first % div].sum())
    else:  # voces de antes: solo se guardaron los golpes, y con ellos se sabe dónde cae el pulso, no cuál es el uno
        hit = np.interp(t, np.arange(len(env)) * STEP, o)
        hit = hit[: len(hit) // div * div].reshape(-1, div).mean(0)
        first = int(np.argmax(hit))
        firm = min(1.0, 1.1 - .4 * np.sort(hit)[-2] / hit[first])
    beats, n = line.beats((k[0] + first) / div % 1, -.05, end)
    # Y al milímetro: donde de verdad suenan los golpes de esos pulsos.
    near = np.arange(-5, 6) * STEP
    fold = np.array([np.interp(beats + d, np.arange(len(o)) * STEP, o).mean() for d in near])
    i = int(np.clip(np.argmax(fold), 1, len(near) - 2))
    l, c, r = fold[i - 1:i + 2]
    beats = beats + near[i] + STEP * float(np.clip(.5 * (l - r) / (l - 2 * c + r - 1e-9), -.5, .5)) + manner.HIT
    return Grid(beats, num, int((k[0] + first) // div - n) % num if sure >= .8 else None, sure, "music", firm)


# ------------------------------------------------------------------------------------------------ con la voz sola
# Lo mismo que RATES, para las entradas de las sílabas: ajustado con 70 canciones de verdad (la verdad, el tempo de su música).
VOICE = (.25, 1.3), (.5, 1.4), (1, 1.2), (2, 2.0), (3, .6), (4, 1.6)
# En qué semicorcheas del compás suelen caer las sílabas que se alargan (logaritmo de cuántas veces más que al azar): 44 canciones de verdad en cuatro idiomas.
HELD = np.array([.7, -.8, -.1, -.5, -.1, -.5, .3, -.2, .3, -.8, -.1, -.4, .3, -.3, .7, .1])
# Con la voz sola: en cuáles caen las sílabas (como HELD) y en cuáles sube el tono respecto a las de al lado (en desviaciones). De 20 canciones en español.
MANY = np.array([.1, -.2, .15, -.1, .2, -.2, .3, -.1, .15, -.1, 0, 0, .1, -.4, .2, -.4])
LEAN = np.array([.15, 0, 0, -.15, -.05, -.05, -.05, 0, .15, 0, .05, -.15, 0, -.1, 0, -.15])


def _fit(count, table):
    """Lo bien que casan unas cuentas por semicorchea del compás con lo que se espera, poniendo el uno en cada una."""
    return np.array([(np.roll(count, -p) * table).sum() for p in range(16)])


def _held(at, onsets):
    """Dónde pondrían el uno las sílabas que se alargan. at: semicorchea en la que cae cada una."""
    size = np.diff(np.sort(np.asarray(onsets, np.float64)))
    size = np.maximum(0, np.minimum(size / (np.median(size) + 1e-9), 3) - .6)
    late = np.angle(np.exp(2j * np.pi * at).mean() + 1e-12) / (2 * np.pi)   # quien canta puede ir por detrás del pulso (y la vocal empieza después)
    late = late + (late < -.25)
    return _fit(np.bincount(np.round(at[:-1] - late).astype(int) % 16, size, 16), HELD) / np.sqrt(size.sum() + 1)


def _lean(v):
    """Lo que destaca cada sílaba de las dos de antes y las dos de después, en desviaciones."""
    pad = np.concatenate([np.full(2, np.nan), v, np.full(2, np.nan)])
    near = np.stack([pad[i: i + len(v)] for i in (0, 1, 3, 4)])
    has = np.isfinite(near)
    out = np.where(np.isfinite(v) & has.any(0), np.nan_to_num(v) - np.where(has, near, 0).sum(0) / np.maximum(1, has.sum(0)), 0.0)
    out = np.clip(out, *np.percentile(out, [3, 97]))
    return (out - out.mean()) / (out.std() + 1e-9)


def grid_by_voice(onsets, weights=None, hint=None):
    """La rejilla con la voz sola, o None si no se saca un tempo firme. onsets: segundos en los que entra cada sílaba. weights: el tono de cada una en semitonos
    (NaN donde no se sepa), o algo que destaque las que se apoyan: se compara con las de al lado. hint: el tempo que dice el nombre del archivo.
    El tempo sale casi siempre, y con él lo que va de una sílaba a otra. Cuál es el uno no se oye en una voz sola: no se dice. Y en qué parte del pulso cae
    cada sílaba solo se adivina, por dónde sube el tono: acierta seis de cada diez veces, y las demás va casi siempre media vuelta corrida (firm lo avisa)."""
    t = np.asarray(onsets, np.float64)
    order = np.argsort(t, kind="stable")
    t = t[order]
    if len(t) < 60 or t[-1] - t[0] < 9 * BLOCK * STEP:
        return None
    start = float(t[0]) - 1
    at = (t - start) / STEP
    i = at.astype(int)
    o = np.bincount(i, 1 - at + i, i[-1] + 300) + np.bincount(i + 1, at - i, i[-1] + 300)
    o *= len(o) / len(t)
    f, s = _tempos(o, VOICE, np.ones(len(o)))
    f, gap = _best(f, s + 2 * _same(f * 60, hint, .004) if hint else s)
    line = _Line(o, f, .001)
    if gap < 1.3 or line.straight < .78:  # sin metrónomo, o pegada a trozos: no hay rejilla que valga
        return None
    div = line.div
    spot = np.round(line.at(t - start) * div).astype(int)
    if div == 4:
        count = np.bincount(spot % 16, minlength=16)
        score = .3 * _fit(count, MANY)
        if weights is not None:
            score = score + _fit(np.bincount(spot % 16, _lean(np.asarray(weights, np.float64)[order]), 16), LEAN) - _fit(count, LEAN ** 2 / 2)
        score = score * min(.5, 150 / len(t))  # más sílabas de la misma canción repiten lo mismo: no dan más certeza
        p = np.exp(score - score.max()).reshape(4, 4).sum(0)
    else:
        p = np.bincount(spot % 3, minlength=3) ** 2.0
    part = int(np.argmax(p))
    return Grid(line.beats(part / div, 0, t[-1] - start + 1)[0] + start, 4, None, 0.0, "voice", p[part] / p.sum())


def tempo_in_name(name):
    """El tempo que dice el nombre de un archivo («Mi tema (acapella) 140bpm.wav» -> 140.0), o None. Un número suelto puede ser un año o una duración."""
    number = r"(\d{2,3}(?:[.,]\d{1,2})?)"
    m = re.search(r"(?<!\d)(?<!\d[.,])" + number + r"[ _-]*bpm|(?<![a-z])bpm[ _:=-]*" + number + r"(?!\d)", str(name), re.I)
    v = float((m.group(1) or m.group(2)).replace(",", ".")) if m else 0
    return v if 50 <= v <= 220 else None
