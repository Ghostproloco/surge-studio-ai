"""Que lo que compone la IA vaya al tempo pedido y con cada parte en su sitio (RICJURAM STUDIOS).

La red que compone acierta el genero y el tono, pero el tempo lo pone a su manera: pidiendo 92 escribe a 90, y pidiendo 140, a veces a 150. Va clavada
a ese tempo, asi que no hay que tirar nada: se le vuelve a leer la misma partitura con cada compas al paso que se pidio. No se estira el sonido (que
todavia no existe): cambian de sitio las notas, y el tono y el timbre se quedan como estaban.

Se mira a los tres pasos de los ocho que da la red para ir del ruido a la musica: ahi ya se sabe a que tempo va y donde entra la bateria, y se lee
de sus numeros, sin pasarlos a sonido, con una cuenta lineal (rhythm_table.py). Medio segundo por cancion; solo pide NumPy."""
import numpy as np

NEAR = 0.045  # lo que se puede ir de tempo sin tocar la partitura: el programa lo cuadra estirando, y releerla puede cambiar el tono
CLEAR = 2.0  # lo claro que tiene que estar el tempo para fiarse
TRAPS, TRIES = (150.0, 100.0, 75.0), 2  # pulsos de dos, tres y cuatro codigos justos: a veces la que toca se agarra a ellos sin que sea lo escrito
SIDE, FRAME, STEP = 4, 25, 0.01  # pasos de la red a cada lado; pasos por segundo; y segundos entre golpe y golpe
INTRO, VERSE, RISE, CHORUS, BRIDGE, OUTRO = range(6)  # las partes, con los numeros de SURGE
ZONES = ((30, 150), (150, 800), (800, 4000), (4000, 16000))  # Hz

_table = {}


def _read(z, what):
    """what: 'hits', cuanto sube el sonido cada 10 ms en cada zona; 'levels', cuanto suena cada paso en cada zona, en dB. z: (pasos, 64)."""
    if not _table:
        from .rhythm_table import table

        _table.update(table())
    z = np.asarray(z, np.float32)
    wide = np.pad(z, ((SIDE, SIDE), (0, 0)), "edge")
    seen = np.concatenate([wide[i:i + len(z)] for i in range(2 * SIDE + 1)] + [np.eye(5, dtype=np.float32)[np.arange(len(z)) % 5]], 1)
    a, b, c = _table[what]
    return ((seen - b) @ a + c).reshape(-1, 4)


def hits(z):
    return _read(z, "hits")


def tempo(z, asked, within=0.15):
    """(pulsos por minuto, claridad) de lo que va a tocar, buscando cerca de lo pedido. La claridad es cuanto gana a cualquier otro tempo."""
    g = hits(z)
    g = (g - g.mean(0)) / (g.std(0) + 1e-6) * np.hanning(len(g))[:, None]  # sin los bordes: un trozo corto no da picos falsos a los lados
    size = 1 << int(np.ceil(np.log2(8 * len(g))))  # ocho veces mas fino de lo que da el largo
    far = np.abs(np.fft.rfft(g, size, axis=0))
    grid = asked * np.arange(1 - within, 1 + within, 0.0002)
    line, score = np.arange(len(far)), np.zeros(len(grid))
    for times, weight in ((0.5, 0.7), (1, 1), (2, 1), (4, 0.7)):
        for zone in range(4):
            score += weight * np.interp(grid / 60 * times * STEP * size, line, far[:, zone])
    i = int(score.argmax())
    rest = score[np.abs(grid - grid[i]) > max(1.5, 90 / (len(g) * STEP))]
    return float(grid[i]), float(score[i] / (rest.max() + 1e-9)) if len(rest) else 0.0  # en unos pocos segundos no se distingue un tempo de otro


def heard(x, rate):
    """Lo mismo que 'hits', pero de un audio: para saber como son los golpes de la mezcla de SURGE. x: una pista."""
    size, hop = 2048, int(rate * STEP)
    x = np.pad(np.asarray(x, np.float32), (size // 2, size // 2))
    frames = np.lib.stride_tricks.sliding_window_view(x, size)[::hop]
    freq, window = np.fft.rfftfreq(size, 1 / rate), np.hanning(size)
    power = np.concatenate([np.stack([p[:, (freq >= a) & (freq < b)].sum(1) for a, b in ZONES], 1)
                            for p in (np.abs(np.fft.rfft(frames[i:i + 500] * window, axis=1)) ** 2 for i in range(0, len(frames), 500))])
    power = np.log10(power + 1e-9 * power.sum(1).max() + 1e-30)
    return np.maximum(0, np.diff(power, axis=0, prepend=power[:1]))


def _bar(g, bpm, beats):
    """El compas medio, cada 10 ms, de los compases con bateria. g: golpes."""
    bar = beats * 60 / bpm / STEP
    n, wide = int(len(g) / bar), int(round(bar))
    if n < 1:
        return np.zeros((wide, 4))
    at = (np.arange(n)[:, None] * bar + np.arange(wide) * bar / wide).round().astype(int).clip(0, len(g) - 1)
    each = np.maximum(0, g[at])  # (compases, 10 ms, zonas)
    full = each[:, :, 3].mean(1)
    return each[full > 0.5 * np.percentile(full, 85)].mean(0)


def groove(x, rate, bpm, beats=4):
    """El dibujo de la bateria de una mezcla que empieza en el uno: que suena en cada semicorchea del compas."""
    mean = _bar(heard(x, rate), bpm, beats)
    n = 4 * beats
    at = (np.arange(n) * len(mean) / n).round().astype(int)
    return np.maximum(np.maximum(mean[at], mean[(at + 1) % len(mean)]), mean[at - 1])


def first(z, bpm, beats=4, pattern=None):
    """Segundos hasta el primer uno, entre menos medio compas y mas medio. Se gira el dibujo de la bateria hasta que casa con 'pattern' (lo que da
    'groove'). Los hay que casan casi igual a medio compas: gana un poco el que caiga cerca del principio, que es por donde se empieza a escribir."""
    if pattern is None:
        return 0.0
    level, n = _read(z, "levels"), 4 * beats
    rise = np.maximum(0, np.diff(level, axis=0, prepend=level[:1]))
    fine = np.arange(len(rise) * 4) / 4
    rise = np.stack([np.interp(fine, np.arange(len(rise)), rise[:, zone]) for zone in range(4)], 1)
    # Los golpes dicen el momento justo, y lo que sube cada zona, si es bombo, caja o platos: por separado, ninguno de los dos basta.
    mean = sum((x - x.mean(0)) / (x.std(0) + 1e-9) for x in (_bar(hits(z), bpm, beats), _bar(rise, bpm, beats)))
    wide = len(mean)
    mean = np.maximum(np.maximum(mean, np.roll(mean, 1, 0)), np.roll(mean, -1, 0))
    want = pattern - pattern.mean(0)
    want = want / (np.linalg.norm(want, axis=0) + 1e-9)
    at = (np.arange(wide)[:, None] + (np.arange(n) * wide / n).round().astype(int)) % wide
    got = mean[at] - mean[at].mean(1, keepdims=True)  # (sitio del uno, semicorcheas, zonas)
    got = got / (np.linalg.norm(got, axis=1, keepdims=True) + 1e-9)
    where = (np.arange(wide) + wide // 2) % wide - wide // 2
    match = ((got * want).sum(1) @ np.array([0.3, 1, 1, 0.6])) * (1 - 0.3 * np.abs(where) / wide)
    return float(where[match.argmax()] * beats * 60 / bpm / wide)


def bars(z, bpm, beats=4, one=0.0):
    """(cuanto suena, cuantos agudos) cada compas entero, en dB. Los agudos dicen si lleva bateria."""
    level, bar = _read(z, "levels"), beats * 60 / bpm
    out = []
    for k in range(int((len(level) / FRAME - one) / bar + 0.05)):
        a, b = (int(round(max(0.0, one + i * bar) * FRAME)) for i in (k, k + 1))
        out.append((10 ** (level[a:max(b, a + 1)] / 10)).mean(0))
    out = np.array(out).reshape(-1, 4)
    return 10 * np.log10(out.sum(1) + 1e-9), 10 * np.log10(out[:, 3] + 1e-9)


def arrange(level, highs, form):
    """De que compas de los escritos sale cada compas de la cancion. form: [(parte, compases)]. None si no hay de donde sacarla.
    Entrada: lo de antes de que entre la bateria. Estribillo: los ocho compases con mas fuerza, y siempre los mismos. Verso: lo mas largo
    de lo que queda. Final: los ultimos. Se corta siempre por frases de cuatro contadas desde que entra la bateria."""
    n, on, runs = len(level), highs > np.percentile(highs, 85) - 11, []
    for k in range(n):
        if on[k] and runs and k - runs[-1][1] < 2:  # un compas suelto sin bateria no parte la frase
            runs[-1][1] = k + 1
        elif on[k]:
            runs.append([k, k + 1])
    runs = [(a, b) for a, b in runs if b - a >= 8]
    if not runs:
        return None
    push, phrases = level + highs / 2, [(a, b) for start, b in runs for a in range(start, b - 3, 4)]
    chorus = max((a for a, b in phrases if b - a >= 8), key=lambda a: push[a:a + 8].mean())
    end = next(b for a, b in phrases if a == chorus)
    free = [(a, (chorus if a < chorus < b else b) - a) for a, b in phrases if not chorus <= a < chorus + 8]
    free = [(a, room // 4 * 4) for a, room in free if room >= 4] or [(chorus, 8)]

    def fill(a, room, need):
        return [a + k % room for k in range(need)]

    out = []
    for part, need in form:
        if part == CHORUS:
            out += fill(chorus, need if end - chorus >= need else 8, need)
        elif part == INTRO and runs[0][0]:
            out += [runs[0][0] - need + k if runs[0][0] >= need else (k - need) % runs[0][0] for k in range(need)]  # acaba siempre en el que da paso a la bateria
        elif part == OUTRO:
            out += list(range(max(0, n - need), n)) + [n - 1] * max(0, need - n)
        elif part == RISE and chorus >= need:
            out += list(range(chorus - need, chorus))
        else:
            gap = [k for k in range(runs[0][0], runs[-1][1]) if not on[k]] if part == BRIDGE else []
            a, room = (gap[0], len(gap)) if len(gap) >= 4 and gap[-1] - gap[0] == len(gap) - 1 else max(free, key=lambda f: (min(f[1], need), -f[0]))
            out += fill(a, room, need)
    return out


def same(n, need):
    """Los compases por su orden cuando no se sabe la forma: si faltan, se repite la frase de antes de las cuatro ultimas; si sobran, se quita de ahi. El
    principio y el final se quedan."""
    if n >= need or n < 8:
        return list(range(min(n, need) - min(4, need, n))) + list(range(n - min(4, need, n), n))
    out = list(range(n - 4))
    while len(out) < need - 4:
        out += out[-4:][:need - 4 - len(out)]
    return out + list(range(n - 4, n))


def reread(score, order, bpm, asked, beats=4, one=0.0):
    """La partitura (1, pasos, 64) con el compas i leido del compas order[i], y todos al tempo pedido. bpm, one: los que lleva la escrita."""
    import torch

    bar, new = beats * 60 / bpm, beats * 60 / asked
    t = np.arange(int(round(len(order) * new * FRAME))) / FRAME
    k = np.minimum((t / new + 1e-9).astype(int), len(order) - 1)
    at = ((one + (np.asarray(order)[k] + t / new - k) * bar) * FRAME).clip(0, score.shape[1] - 1)
    low = np.minimum(at.astype(int), score.shape[1] - 2)
    part = torch.from_numpy((at - low).astype(np.float32))[None, :, None].to(score.dtype)
    low = torch.from_numpy(low)
    return score[:, low] * (1 - part) + score[:, low + 1] * part


class Fit:
    """Lo que hace el motor con cada pieza al llegar a los tres pasos: mirar a que tempo va y donde tiene cada parte y, si no es lo pedido, darle otra vez
    la partitura con cada compas en su sitio. notes: lo que ha visto en cada una."""

    def __init__(self, asked, beats=4, form=(), pattern=None, near=NEAR):
        self.near, self.asked, self.beats, self.form, self.pattern, self.notes = float(near), float(asked), int(beats), [(int(a), int(b)) for a, b in form], pattern, {}

    def __call__(self, n, z, score):
        """(partitura, ruido) para empezar otra vez, o None si puede seguir. La partitura solo se rehace una vez."""
        bpm, clear = tempo(z, self.asked)
        note = self.notes.get(n)
        if note and note["again"]:
            note.update(bpm=round(bpm, 2), clear=round(clear, 1))
            return None
        tries = note["tries"] + 1 if note else 0
        note = self.notes[n] = {"written": round(bpm, 2), "bpm": round(bpm, 2), "clear": round(clear, 1), "again": False, "form": False, "tries": tries}
        if clear < CLEAR or not self.form and abs(bpm / self.asked - 1) < self.near:
            return None
        if tries < TRIES and abs(bpm / self.asked - 1) > 0.01 and min(abs(bpm / t - 1) for t in TRAPS) < 0.002:
            return score, tries + 1  # con otro ruido suele leer lo escrito; releerla a ese tempo cambiaria los acordes
        one = first(z, bpm, self.beats, self.pattern)
        level, highs = bars(z, bpm, self.beats, one)
        order = arrange(level, highs, self.form) if self.form and len(level) >= 8 else None
        if order is None:
            if abs(bpm / self.asked - 1) < 0.0005 or not len(level):  # menos de una decima de segundo en tres minutos
                return None
            seconds = score.shape[1] / FRAME
            order = same(len(level), max(1, int(round(seconds * self.asked / 60 / self.beats))))
        else:
            note["form"] = True
        note.update(again=True, one=round(one, 3))
        return reread(score, order, bpm, self.asked, self.beats, one), 0
