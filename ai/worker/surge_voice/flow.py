"""El ritmo con el que canta una persona: en qué paso del compás cae cada sílaba de sus frases, en cuáles se apoya, cuándo entra y cuándo se calla.

Sale de las mismas frases limpias con las que se entrena su voz, ya miradas por manner.py, y de la rejilla de cada canción (bars.py). De cada frase se guarda
solo el ritmo: ni notas ni palabras. Una frase en la que no cuadran las cuentas no se guarda: vale más una muestra corta que una equivocada.

  grids(tomas, oido)     -> la rejilla de cada canción: con su música o, si no la hay, con las entradas de las sílabas
  measure(tomas, grids)  -> lo que va en el perfil («flow»), o None si no hay bastante
  words(flow)            -> lo mismo en una o dos frases, para la ficha de la voz
"""
import math

import numpy as np

from . import bars
from .manner import STEP

FORMAT = 1
MOST, EACH = 96, 48              # frases que se guardan, y de cada manera de decir
FEW, MANY, SPAN = 3, 18, 4       # sílabas de una frase, y los compases que puede durar
VOICE, LINES, TIGHT = 100.0, 8, .30  # s de voz (sin los silencios: los hay en dos minutos de frases limpias), frases buenas y lo pegadas que han de ir para decir algo
EARLY, REST = 1.5, 2.5           # pulsos: lo que puede adelantarse al «uno» la entrada de una frase, y el descanso tras el que la siguiente ya no va seguida
STEADY = .0015                   # lo que puede fallar el tempo de una voz sola: .0011 como mucho, medido con veinte canciones
APART = .45                      # s de silencio tras los que lo que viene ya es otra cosa
JITTER, DRIFT = .028, .012       # s: lo que baila cada sílaba, y lo que se adelanta o se atrasa una frase entera
RISK = .10                       # parte de las sílabas de una frase que puede estar en otro sitio sin que se tire la frase entera
LOOSE = .20                      # lo pegada que ha de ir una frase, como poco, para valer de muestra
RARE = .12                       # parte de las frases que se esperan en tresillos antes de mirar nada
SHIFTS = np.arange(-.03, .031, .005)
USUAL = {4: np.array([.32, .16, .32, .20]), 3: np.array([.40, .30, .30])}  # en qué parte del pulso caen las sílabas, antes de mirar nada


def _said(t, p):
    """Las sílabas de una frase, sin las que salen de partir en dos una misma vocal: en una nota larga la boca se mueve y parece otra. Medido con canciones de
    letra conocida: si entre dos vocales no hay más que un instante (20 ms) y la voz no baja, sobra siempre; si van pegadas y la primera ya era larga, casi siempre."""
    if "said" not in p:
        out = []
        for s in p["syl"]:
            if out:
                a, gap = out[-1], (s[0] - out[-1][2]) * STEP
                level = t.soft[int(min(a[1], s[1])): int(max(a[1], s[1])) + 1]
                if gap < .025 and (gap > .005 or (s[0] - a[0]) * STEP > .28) and min(level[0], level[-1]) - level.min() < 5:
                    out[-1] = a[0], a[1], s[2]
                    continue
            out.append(tuple(s))
        p["said"] = out
    return p["said"]


def _starts(t, syl):
    """Segundo de la canción en el que entra cada sílaba: donde empieza su vocal."""
    return t.at + (np.array([s[0] for s in syl], np.float64) + .5) * STEP


def grids(ts, heard):
    """La rejilla de cada canción. heard: {nº de canción: lo que oyó bars.Ear, si lleva música, y «bpm», si lo dice su nombre}."""
    out = {}
    for src, ear in sorted(heard.items()):
        said = [(t, _said(t, p)) for t in ts if t.src == src for p in t.phrases if _said(t, p)]
        if not said:
            continue
        on, tone = (np.concatenate(v) for v in zip(*((_starts(t, syl), _tones(t, syl)) for t, syl in said)))
        order = np.argsort(on, kind="stable")
        on, tone, g = on[order], tone[order], None
        try:
            g = bars.grid(ear, on) if "env" in ear else None
            if g is None or _fits(g.step(on, 1)).max() < .2:  # sin música, o la voz no cuadra con lo que se ha contado en ella
                sung = bars.grid_by_voice(on, tone, ear.get("bpm"))
                g = _steady(sung, on) if sung else g
        except (ArithmeticError, IndexError, KeyError, TypeError, ValueError):  # una canción que no se deja contar no quita las demás
            pass
        if g is not None:
            out[src] = g
    return out


def _fits(x):
    """Lo que se juntan las sílabas (x: en qué pulso cae cada una) en corcheas, en tresillos y en semicorcheas. 0: al azar."""
    return np.array([abs(np.exp(2j * np.pi * d * x).mean()) for d in (2, 3, 4)])


def _steady(g, on):
    """La rejilla de una voz sola, toda al mismo tempo. bars la tuerce para seguir a quien canta, y donde casi no se canta puede resbalar: de ahí en adelante todo
    cae una semicorchea más allá (pasaba en 5 de 20 canciones; así, en ninguna). Si a un tempo fijo las sílabas no caen casi igual de bien, se deja como estaba."""
    t, bent = on - on[0], g.step(on, 1)
    f = max(g.bpm / 60 * (1 + np.arange(-STEADY, STEADY, 1.5 / (g.bpm * t[-1]))), key=lambda f: _fits(f * t).sum())
    fits = _fits(f * t)
    if fits.sum() < .7 * _fits(bent).sum():
        return g
    d = 3 if fits[1] > fits[2] else 4
    x = f * t - np.angle(np.exp(2j * np.pi * d * f * t).mean()) / (2 * np.pi * d)  # las sílabas, encima de los pasos
    x = x + np.bincount(np.round((bent - x) * d).astype(int) % d, minlength=d).argmax() / d  # y el pulso, donde caía en casi toda la canción
    return bars.Grid(on[0] + (np.arange(np.floor(x[0]) - 1, np.ceil(x[-1]) + 2) - x[0]) / f, g.num, None, 0.0, "voice", g.firm)


def _tones(t, syl):
    """La altura de cada sílaba, en semitonos, en su punto más fuerte (NaN: sin voz)."""
    near = [t.flat[max(0, int(c) - 3): int(c) + 4] for _a, c, _b in syl]
    return np.array([np.median(v[np.isfinite(v)]) if np.isfinite(v).any() else np.nan for v in near])


def _stand_out(t, syl, room):
    """Lo que destaca cada sílaba de las dos de cada lado: más fuerte, más larga (room: pasos hasta la siguiente) o más aguda. 0: como ellas."""
    loud = np.array([t.soft[max(0, int(c) - 2): int(c) + 3].max(initial=-100.0) for _a, c, _b in syl]) / 2.5
    size, high = np.log2(np.clip(room, .5, 8)) / .6, _tones(t, syl) / 1.5
    high = np.where(np.isfinite(high), high, np.median(high[np.isfinite(high)]) if np.isfinite(high).any() else 0.0)
    out = np.zeros(len(syl))
    for v in (loud, size, high):
        for i in range(len(syl)):
            near = np.delete(v[max(0, i - 2): i + 3], min(i, 2))
            out[i] += np.clip(v[i] - near.mean(), -2, 2) / 3 if len(near) else 0.0
    return out


# ------------------------------------------------------------------------------------------------ cuadrar
class _Feel:
    """Cómo se reparten las sílabas de una canción en su rejilla. Se aprende de la propia canción, a vueltas: con lo que se sabe se cuadra cada frase, y con las
    frases cuadradas se sabe más. Así, donde todo va a corcheas, una sílaba que baila no se convierte en una semicorchea que nadie ha cantado."""

    def __init__(self, x, beat):
        """x: todas las sílabas, en pulsos; beat: s de cada pulso."""
        self.beat, self.jitter, self.swing, self.share = beat, JITTER, 0.0, RARE
        self.use = {d: w.copy() for d, w in USUAL.items()}
        four, three = (np.exp(2j * np.pi * d * x).mean() + 1e-12 for d in (4, 3))
        # Lo que va por delante o por detrás del pulso.
        self.lag = float(np.angle(four)) / (8 * np.pi) if abs(three) < 1.3 * abs(four) else float(np.angle(three)) / (6 * np.pi)
        if np.cos(4 * np.pi * (x - self.lag)).mean() < -.2:  # casi todo en las semicorcheas impares no lo canta nadie: es que se atrasa más de lo que parece
            self.lag += .25 if self.lag < 0 else -.25

    def near(self, y, d):
        """Los tres pasos más cercanos a cada sitio, lo que se aparta de ellos (s) y lo creíble que es cada uno."""
        k = np.round(y)[..., None] + np.arange(-1, 2)
        off = (y[..., None] - k - (self.swing * (k % 2) if d == 4 else 0)) * self.beat / d
        return k.astype(int), off, .97 * self.use[d][k.astype(int) % d] * np.exp(-.5 * (off / self.jitter) ** 2) / (self.jitter * math.sqrt(2 * math.pi))

    def fit(self, x, d):
        """Lo bien que cae una frase en una rejilla: (verosimilitud, sus pasos con decimales). Entera puede ir un poco antes o después."""
        y = (x[None] - self.lag - SHIFTS[:, None] / self.beat) * d
        p = np.log(self.near(y, d)[2].sum(-1) + .03 / self.beat).sum(1) - .5 * (SHIFTS / DRIFT) ** 2
        i = int(np.argmax(p))
        return float(p[i]), y[i]

    def read(self, lines):
        """Una vuelta: cada frase en semicorcheas o en tresillos, y lo que se aprende de todas."""
        odds, seen, late, wide, whole = math.log(self.share / (1 - self.share)), {4: 12 * USUAL[4], 3: 12 * USUAL[3]}, [], [], 0.0
        for q in lines:
            (a, y4), (b, y3) = self.fit(q["x"], 4), self.fit(q["x"], 3)
            q["three"] = 1 / (1 + math.exp(-max(-50.0, min(50.0, b - a + odds))))
            for d, y, w in ((4, y4, 1 - q["three"]), (3, y3, q["three"])):
                k, off, p = self.near(y, d)
                p = w * p / (p.sum(-1, keepdims=True) + .03 / self.beat)
                np.add.at(seen[d], k % d, p)
                wide.append(((p * off ** 2).sum(), p.sum()))
                if d == 4:
                    late.append(((p * off * (k % 2)).sum(), (p * (k % 2)).sum(), (p * off * (1 - k % 2)).sum(), (p * (1 - k % 2)).sum()))
            whole += q["three"]
            q["y"] = {4: y4, 3: y3}
        odd, n_odd, even, n_even = np.array(late).sum(0)
        move = even / (n_even + 5)
        self.lag += move / self.beat
        # Con pocas en las impares, las que hay son fallos de oído: si se les hiciera caso, el balanceo saldría de la nada.
        self.swing = float(np.clip(self.swing + (odd / n_odd - move) * 4 / self.beat, -.1, .34)) if n_odd > max(10, .12 * n_even) else 0.0
        s, n = np.array(wide).sum(0)
        self.jitter = float(np.clip(math.sqrt((s + 40 * JITTER ** 2) / (n + 40)), .012, .045))
        self.use = {d: v / v.sum() for d, v in seen.items()}
        self.share = float(np.clip((whole + 8 * RARE) / (len(lines) + 8), .01, .9))

    def place(self, y, d):
        """Pasos enteros, siempre hacia delante, los más creíbles, y lo que se arriesga: la parte de las sílabas que estarán en otro sitio."""
        k, off, p = self.near(y, d)
        sure = p / (p.sum(1, keepdims=True) + .03 / self.beat)
        cost = -np.log(p + 1e-9)
        acc, back = cost[0], []
        for i in range(1, len(y)):
            way = np.where(k[i - 1][None] < k[i][:, None], acc[None], 1e6)
            back.append(way.argmin(1))
            acc = way.min(1) + cost[i]
        j, out = int(np.argmin(acc)), []
        for i in range(len(y) - 1, -1, -1):
            out.append(j)
            j = int(back[i - 1][j]) if i else 0
        row, out = np.arange(len(y)), out[::-1]
        k = k[row, out]
        if (np.diff(k) < 1).any() or (out != sure.argmax(1)).any():  # dos en el mismo paso, o una empujada por la de al lado: se ha oído mal
            return k, 1.0
        if d == 3 and math.sqrt((off[row, out] ** 2).mean()) > 1.2 * self.jitter:  # unos tresillos que bailan más de lo suyo pueden no serlo
            return k, 1.0
        return k, float((1 - sure[row, out]).mean())

    def tight(self, x, d):
        """Lo pegada que va cada sílaba a su paso: 1 clavada, 0 al azar. Donde casi todo va a corcheas se mide en corcheas: a 150 por minuto, con el mismo pulso
        de siempre, en semicorcheas parecería que va suelta."""
        d = 2 if d == 4 and self.use[4][1::2].sum() < .2 else d
        y = (x - self.lag) * d
        y = y - self.swing * (np.round(y) % 2) if d == 4 else y
        return np.cos(2 * np.pi * (y - np.round(y)))


# En qué semicorchea del compás suele empezar una frase (la primera es el uno): encima o un poco antes, y a veces en la mitad.
ENTRY = np.array([1, .45, .6, .2, .25, .1, .25, .15, .25, .1, .2, .1, .45, .45, .9, 1])


def _cut(runs, num, known):
    """Dónde empieza cada frase. runs: lo que se dice de un tirón, [(sitio de cada sílaba en pulsos, s que se calla la voz detrás de cada una, si ahí hay una
    pausa)]. Devuelve de cada uno [(primera sílaba, última + 1)]. Rapeando se enlazan versos sin respirar, y el silencio no basta: cuenta también lo grande que es
    cada hueco, lo que dura una frase corriente y que, en una canción, casi todas empiezan por el mismo sitio del compás. Ese sitio se aprende de ella, a vueltas.
    Los números salen de veinte canciones con el final de cada verso apuntado a mano."""
    size, every = 8 * num, np.arange(8 * num)  # dos compases

    def near(v, c):
        """Mirado cada c semicorcheas, con lo de los lados."""
        v = np.bincount(every % c, v, c)
        return (v + .5 * (np.roll(v, 1) + np.roll(v, -1)))[every % c]

    spots = [np.round(4 * x).astype(int) % size for x, _quiet, _pause in runs]
    usual = max(.05, float(np.median(np.concatenate([np.diff(x) for x, _quiet, _pause in runs]))))
    say = [np.clip(np.log2(np.maximum(np.diff(x), .05) / usual), -1, 2) + 5 * np.minimum(quiet, .3) + 3 * pause for x, quiet, pause in runs]
    place, room = np.concatenate([k[1:] for k in spots]), np.concatenate(say)
    room = (room - room.mean()) / (room.std() + 1e-9)
    count, total = np.bincount(place, minlength=size), np.bincount(place, room, size)
    calm = sum(near(total, c) / np.sqrt(near(count, c) + 1e-9) for c in (size // 2, size)) / 2
    usually = np.resize(ENTRY if num == 4 else np.append(ENTRY[:4], ENTRY[-8:]), size) if known else np.ones(size)
    starts = np.bincount([k[0] for k in spots], minlength=size)
    for _ in range(3):
        lift = .25 * np.clip(calm, -2, 3)
        for c in (size // 2, size):
            v, u = near(starts, c), near(usually, c)
            lift = lift + .75 * np.log(v / (v.mean() + .5) + 3 * u / u.mean())
        lift, starts, out = lift - lift.mean(), np.zeros(size), []
        for (x, _quiet, _pause), k, e in zip(runs, spots, say):
            worth, best, back = np.append(0, e + lift[k[1:]] - 2.5), np.zeros(len(x) + 1), [0]
            for b in range(1, len(x) + 1):
                a = np.arange(max(0, b - MANY), b)
                v = best[a] + worth[a] - 1.7 * np.log((b - a) / 11) ** 2 - 3 * (b - a < FEW) - 1e6 * (x[b - 1] - x[a] > SPAN * num - .5)
                back.append(int(a[np.argmax(v)]))
                best[b] = v.max()
            cuts, b = [], len(x)
            while b > 0:
                cuts.append((back[b], b))
                b = back[b]
            out.append(cuts[::-1])
            np.add.at(starts, k[[a for a, _b in cuts]], 1)
    return out


def _leans(out):
    """En qué sílabas se apoya: las que destacan, y más que las de al lado. Una, al menos."""
    return [i for i in range(len(out)) if out[i] > .25 and out[i] >= out[max(0, i - 1): i + 2].max()] or [int(np.argmax(out))]


def _runs(ts, src):
    """Lo que se dice de un tirón en una canción: las sílabas seguidas de una toma, sin un silencio largo en medio. [(toma, [(sílaba, frase)])]"""
    out = []
    for t in sorted((t for t in ts if t.src == src), key=lambda t: t.at):
        last = None
        for p in t.phrases:
            said = _said(t, p)
            if said:
                if last is None or (p["a"] - last["b"]) * STEP > APART:
                    out.append((t, []))
                out[-1][1].extend((s, p) for s in said)
                last = p
    return [(t, row) for t, row in out if len(row) >= FEW]


def _lines(ts, src, grid):
    """Las frases de una canción, cuadradas en su rejilla, de la primera a la última."""
    num, known, runs = grid.num, grid.one is not None, _runs(ts, src)
    if not runs:
        return []
    spot = lambda seconds: np.asarray(grid.step(np.asarray(seconds, np.float64), 4), np.float64) / 4
    every = [spot(_starts(t, [s for s, _p in row])) for t, row in runs]
    feel, rests = _Feel(np.concatenate(every), 60 / grid.bpm), []
    for t, row in runs:
        quiet = [float((t.soft[int(a[1]): int(b[0]) + 1] < t.loud - 20).sum()) * STEP for (a, _p), (b, _q) in zip(row, row[1:])]
        rests.append((np.array(quiet), np.array([p is not q for (_a, p), (_b, q) in zip(row, row[1:])])))
    out = []
    for (t, row), x, cuts in zip(runs, every, _cut([(x - feel.lag, *k) for x, k in zip(every, rests)], num, known)):
        for a, b in cuts:
            says = [p["kind"] for _s, p in row[a:b] if p.get("kind")]
            if b - a < FEW or not says:
                continue
            last, p = row[b - 1]
            stop = min(int(p["b"]), int(row[b][0][0]) if b < len(row) else t.n)  # se calla al acabar la frase, al empezar la siguiente o donde se apaga la voz
            low = np.flatnonzero(t.soft[int(last[1]):stop] < t.loud - 20)
            out.append({"t": t, "syl": [s for s, _p in row[a:b]], "x": x[a:b], "say": max(sorted(set(says)), key=says.count),
                        "quiet": float(spot(t.at + (int(last[1]) + int(low[0]) if len(low) else stop) * STEP))})
    for _ in range(5 if out else 0):
        feel.read(out)
    for q in out:
        d = q["grid"] = 3 if q["three"] > .9 else 4
        q["k"], q["risk"] = feel.place(q["y"][d], d)
        first = int(q["k"][0])
        q["ref"] = math.floor((first / d + EARLY) / num) * num if known else first // d  # el pulso desde el que se cuenta
        q["at"] = q["k"] - q["ref"] * d
        q["end"] = max(int(round((q["quiet"] - feel.lag) * d)) - q["ref"] * d, int(q["at"][-1]) + 1)
        q["bpm"], q["num"], q["one"], q["src"] = grid.bpm, num, known, src
        q["on"] = _leans(_stand_out(q["t"], q["syl"], np.append(np.diff(q["k"]), max(1, q["end"] - q["at"][-1])) * 4 / d))
        q["tight"] = feel.tight(q["x"], d)
        if q["tight"].mean() < LOOSE or .15 < q["three"] <= .9:  # no va con el compás, o no está claro si son tresillos: a saber dónde quería caer
            q["risk"] = 1.0
    for q, r in zip(out, out[1:]):
        # Dónde empieza el compás, o la mitad del compás, en el que entra cada una: la distancia es lo que dura la primera con su descanso.
        a, b = (v["ref"] + (num / 2 if num == 4 and v["at"][0] >= EARLY * v["grid"] else 0) for v in (q, r))
        if known and r["x"][0] - q["quiet"] < REST and 0 < b - a <= SPAN * num:
            q["bars"] = (b - a) / num
    return out


# ------------------------------------------------------------------------------------------------ la muestra
def _heard(q):
    """Cómo suena una frase, para reconocer la que se repite: qué sonido hay cada 20 ms o, si no se sabe, la nota. No se guarda."""
    t, a, b = q["t"], max(0, int(q["syl"][0][0]) - 5), int(q["syl"][-1][2]) + 5
    if t.sounds is not None:
        v = t.sounds[a:b:2]
    else:
        m = np.where(t.voiced[a:b:2], t.flat[a:b:2], np.nan)
        v = np.nan_to_num(np.exp(-.5 * (m[:, None] - np.nanmedian(m) - np.arange(-12, 13)) ** 2)) if np.isfinite(m).any() else np.zeros((len(m), 25))
    return v / np.sqrt((v * v).sum(1, keepdims=True) + 1e-9)


def _again(a, b):
    """La misma frase otra vez (el estribillo que vuelve, una canción puesta dos veces): cae casi en los mismos pasos y suena a lo mismo. Medido con canciones
    de verdad: dos frases distintas se parecen .25, y .46 como mucho; la misma, de .57 en adelante. Solo por las notas hace falta que se parezcan más."""
    if a["grid"] != b["grid"] or abs(len(a["at"]) - len(b["at"])) > 3 or abs(a["bpm"] / b["bpm"] - 1) > .02 or a["heard"].shape[1] != b["heard"].shape[1]:
        return False
    if 2 * len(set(a["at"].tolist()) & set(b["at"].tolist())) < .6 * (len(a["at"]) + len(b["at"])):
        return False
    for s in range(-5, 6):
        x, y = a["heard"][max(0, s):], b["heard"][max(0, -s):]
        n = min(len(x), len(y))
        if n > 8 and (x[:n] * y[:n]).sum(1).mean() > (.8 if a["t"].sounds is None else .5):
            return True
    return False


def _pick(good):
    """Hasta 96 frases, 48 como mucho de cada manera de decir: por turnos entre canciones y, en cada una, entre cortas, medianas y largas. Antes, las que cuadran
    sin dudas, y entre ellas da igual cuál: si fueran solo las mejores, saldrían las más sencillas."""
    kinds = {}
    for i, q in enumerate(good):
        q["turn"] = q["risk"] > RISK / 2, i * .618 % 1
        kinds.setdefault(q["say"], []).append(q)
    room = {k: min(EACH, len(v)) for k, v in kinds.items()}
    while sum(room.values()) > MOST:
        room[max(room, key=lambda k: (room[k], k))] -= 1
    out = []
    for k, v in kinds.items():
        songs, size = {}, lambda q: (len(q["at"]) > 6) + (len(q["at"]) > 11)
        for q in sorted(v, key=lambda q: q["turn"]):
            songs.setdefault(q["src"], {}).setdefault(size(q), []).append(q)
        took = {s: 0 for s in songs}
        got = []
        while len(got) < room[k]:
            for s in sorted(songs):
                if songs[s] and len(got) < room[k]:
                    want = sorted(songs[s])[took[s] % len(songs[s])]
                    got.append(songs[s][want].pop(0))
                    took[s] += 1
                    if not songs[s][want]:
                        del songs[s][want]
        out += got
    return sorted(out, key=lambda q: (q["src"], q["x"][0]))


def _bpm(v):
    """Con un decimal, y siempre de 80 a menos de 160."""
    return min(159.9, max(80.0, round(float(v), 1)))


def _told(q):
    """Una frase, tal como se guarda."""
    out = {"say": q["say"], "bpm": _bpm(q["bpm"]), "grid": q["grid"], "one": q["one"], "at": [int(v) for v in q["at"]], "on": q["on"], "end": int(q["end"])}
    if q["num"] != 4:
        out["num"] = q["num"]
    if "bars" in q:
        out["bars"] = q["bars"] if q["bars"] % 1 else int(q["bars"])
    return out


def measure(ts, grids):
    """El ritmo de una persona, de sus tomas ya miradas (manner.study) y la rejilla de cada canción. None si hay poco o no se sabe bien."""
    songs, every, good = {}, [], []
    for src, g in sorted(grids.items()):
        lines = _lines(ts, src, g)
        if lines and np.concatenate([q["tight"] for q in lines]).mean() >= TIGHT:  # si no, o no canta con esa música o está mal contada
            every += lines
            songs[src] = g, sum(len(q["at"]) for q in lines)
    if sum((p["b"] - p["a"]) * STEP for t in ts if t.src in songs for p in t.phrases) < VOICE:
        return None
    for q in sorted((q for q in every if q["risk"] < RISK), key=lambda q: q["risk"]):
        q["heard"] = _heard(q)
        if not any(_again(q, o) for o in good):
            good.append(q)
    if len(good) < LINES:
        return None
    n = sum(size for _g, size in songs.values())
    near = lambda bpm: [(g.bpm, size) for g, size in songs.values() if abs(g.bpm / bpm - 1) < .04]
    most = near(max((g.bpm for g, _size in songs.values()), key=lambda bpm: (sum(size for _b, size in near(bpm)), -bpm)))
    out = {"v": FORMAT, "songs": len(songs), "n": n, "tight": round(float(np.concatenate([q["tight"] for q in every]).mean()), 2),
           "tempo": _bpm(sum(b * size for b, size in most) / sum(size for _b, size in most)), "triplet": round(float(np.mean([q["grid"] == 3 for q in good])), 2)}
    first = np.array([q["at"][0] / q["grid"] for q in good if q["one"]])
    if len(first) >= LINES:
        out.update(early=round(float((first < 0).mean()), 2), late=round(float((first >= 1).mean()), 2))
    out["by"] = "music" if 2 * sum(size for g, size in songs.values() if g.by == "music") >= n else "voice"
    out["lines"] = [_told(q) for q in _pick(good)]
    return out


# ------------------------------------------------------------------------------------------------ en palabras
def words(flow):
    """Su ritmo en una o dos frases, para la ficha de la voz. La voz puede venir de otra persona: con cualquier cosa rara, nada."""
    try:
        return _words(flow)
    except (ArithmeticError, AttributeError, IndexError, KeyError, TypeError, ValueError):
        return []


def _words(flow):
    lines, out = flow["lines"], []
    if len(lines) < LINES:
        return []
    three, early, late = flow["triplet"], flow.get("early"), flow.get("late")
    if three >= .6:
        out.append("Va casi siempre en tresillos.")
    elif three >= .14:
        out.append("Mete tresillos en una de cada %s frases." % ("dos", "tres", "cuatro", "cinco", "seis", "siete")[int(round(1 / three)) - 2])
    if early is not None and early >= .6:
        out.append("Casi siempre empieza la frase un poco antes del golpe fuerte.")
    elif late is not None and late >= .6:
        out.append("Casi siempre deja pasar el golpe fuerte y entra después.")
    elif early is not None and sum(x["one"] and x["at"][0] == 0 for x in lines) >= .6 * len(lines):
        out.append("Casi siempre entra justo en el golpe fuerte.")
    # Lo seguido que va, en lo que más hace: los pasos que ocuparía si todas las sílabas fueran como las más corrientes de esa canción, entre los que ocupa.
    says = [x["say"] for x in lines]
    main = max(("spoken", "melodic", "sung"), key=says.count)
    full = whole = 0
    for bpm in {x["bpm"] for x in lines if x["say"] == main}:
        gaps = [(b - a) / x["grid"] for x in lines if (x["say"], x["bpm"]) == (main, bpm) for a, b in zip(x["at"], x["at"][1:])]
        full, whole = full + len(gaps) * max(sorted(set(gaps)), key=gaps.count), whole + sum(gaps)
    if main != "sung" and full > (.8 if main == "spoken" else .85) * whole:
        out.append("%s seguido, casi sin huecos." % ("Rapea" if main == "spoken" else "Canta"))
    elif full < .6 * whole:
        out.append("Deja aire entre las palabras.")
    return out[:2]
