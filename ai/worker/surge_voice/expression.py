"""Cómo se canta una línea: de las notas de la partitura saca los tiempos, el tono, la fuerza y la respiración.

Solo cuentas, sin modelos ni grabaciones. Todo lo que varía sale de una semilla: con la misma, siempre la misma toma.

Quien canta no va de nota en nota como un teclado: llega a la nueva mientras dice la consonante y está en ella cuando
suena la vocal, se pasa un poco y vuelve, coge los acentos desde abajo, deja el vibrato para el final de las notas
largas y suelta la frase bajando. retune() acerca eso a escalones limpios, como hace un corrector de afinación.
"""
from dataclasses import dataclass, fields

import numpy as np

from .guide import UNVOICED, VOWELS

STEP = .01  # s: un valor de tono y de fuerza por trama de la conversión
REST = .12  # s de silencio a partir de los que una nota empieza de nuevo, sin venir de la anterior
LONG = .50  # s: por debajo, una nota nunca lleva vibrato
TAIL = .16  # s que se deja morir la última nota después de su final
# Lo que baja el tono (semitonos) al cerrar la boca en cada consonante con voz.
DIP = {**dict.fromkeys("bdɡβðɣʝ", .35), **dict.fromkeys("mnɲŋlʎɾjw", .12), "r": .5}
# Lo que suena de menos cada vocal dicha con la misma fuerza (dB): con la boca más cerrada sale menos voz.
QUIET = {"a": 0.0, "e": -1.0, "o": -1.0, "i": -3.0, "u": -3.0}


@dataclass
class Style:
    """Manera de cantar, de 0 a 1."""
    glide: float = .3    # ligar las notas y cogerlas desde abajo
    vibrato: float = .3
    tune: float = .3     # 1 = escalones limpios (autotune duro)
    energy: float = .6   # diferencia entre lo fuerte y lo flojo
    breath: float = .4
    loose: float = .2    # apartarse del compás

    @classmethod
    def read(cls, data):
        out = cls()
        for f in fields(cls):
            v = (data or {}).get(f.name)
            if isinstance(v, (int, float)) and np.isfinite(v):
                setattr(out, f.name, float(np.clip(v, 0, 1)))
        return out


def read_syllables(line):
    """Las sílabas de una línea de la petición, como las quiere guide.py y con la fuerza de cada nota en 'vel'."""
    out = []
    for s in line.get("syllables") or []:
        notes = sorted((float(n["t"]), float(n["d"]), float(n["midi"]), float(n.get("vel", .75)))
                       for n in s.get("notes") or [])
        phones, core = [str(p) for p in s.get("phones") or []], int(s.get("core", -1))
        if not notes:
            continue
        if core < 0:  # peticiones sin 'core': la vocal más abierta
            core = min((i for i, p in enumerate(phones) if p in VOWELS), key=lambda i: "aeoiu".index(phones[i]), default=0)
        if not 0 <= core < len(phones):
            raise ValueError("a la sílaba «%s» le faltan los sonidos" % s.get("text", ""))
        if phones[core] not in VOWELS:
            raise ValueError("a la sílaba «%s» le falta una vocal" % s.get("text", ""))
        if not np.isfinite(notes).all() or not all(0 < n[2] < 128 for n in notes):
            raise ValueError("la sílaba «%s» tiene una nota que no es válida" % s.get("text", ""))
        out.append({"text": str(s.get("text", "")), "phones": phones, "core": core, "word": int(s.get("word", len(out))),
                    "stress": bool(s.get("stress")), "notes": [[t, t + max(.04, d), m] for t, d, m, _ in notes],
                    "vel": [min(1.0, max(0.0, n[3])) for n in notes]})
    if not out:
        raise ValueError("no tiene ninguna nota que cantar")
    flat = [n for s in out for n in s["notes"]]
    for a, b in zip(flat, flat[1:]):
        if b[0] < a[0] + .03:
            raise ValueError("tiene notas fuera de orden o demasiado juntas")
        a[1] = min(a[1], b[0])
    return out


# ---------------------------------------------------------------- tiempos
def humanize(syllables, style, delivery, rng, double=False):
    """Aparta las entradas unos milisegundos del compás, cada una arrastrada por la anterior. Cuanto más juntas van las
    notas, menos: en un rap rápido, 10 ms ya se oyen como un tropiezo. Un doble se aparta algo más y en cada sílaba lo
    suyo: dos voces a la vez exacta suenan a una sola con eco. Que vaya detrás de la principal ya lo trae la petición."""
    loose = style.loose * (.5 if delivery == "spoken" else 1.0)
    begin = [s["notes"][0][0] for s in syllables]
    space = np.diff(begin, prepend=begin[0] - 1, append=begin[-1] + 1)
    late = np.clip(rng.normal(.006, .008), -.012, .022) * loose + (rng.uniform(.001, .006) if double else 0)
    x, out = 0.0, []
    for i, s in enumerate(syllables):
        x = .6 * x + rng.normal(0, .011 * loose + (.007 if double else 0))
        near = min(space[i], space[i + 1])
        move = (late + x) * (.6 if s["stress"] else 1.0) * min(1.0, max(.3, near / .35))
        move = float(np.clip(move, -.12 * near, .12 * near))
        out.append(dict(s, notes=[list(n) for n in s["notes"]]))
        notes = out[-1]["notes"]
        for k, n in enumerate(notes):
            n[0] += move * (1.0 if k == 0 else .5)
            if k:
                notes[k - 1][1] = min(notes[k - 1][1], n[0]) if notes[k - 1][1] < s["notes"][k][0] - .005 else n[0]
        if i:
            last, was = out[i - 1]["notes"][-1], syllables[i - 1]["notes"][-1][1]
            last[1] = notes[0][0] if was > begin[i] - .02 else min(last[1], notes[0][0])  # si iban ligadas, siguen ligadas
        notes[-1][1] = max(notes[-1][1], notes[-1][0] + .04)
    if double:
        end = out[-1]["notes"][-1]
        end[1] = max(end[0] + .08, end[1] - rng.uniform(.01, .05))  # y suelta antes que la principal
    return out


# ---------------------------------------------------------------- tono
def _ramp(x):
    x = np.clip(x, 0, 1)
    return x * x * (3 - 2 * x)


def _noise(n, low, high, rng):
    """Ruido de valor eficaz 1 entre dos frecuencias (Hz)."""
    size = 1 << int(np.ceil(np.log2(n + 512)))
    spec = np.fft.rfft(rng.standard_normal(size))
    f = np.fft.rfftfreq(size, STEP)
    spec[(f < low) | (f > high)] = 0
    d = np.fft.irfft(spec, size)
    return d[:n] / np.sqrt(np.mean(d * d))


def _notes(syllables, pieces):
    """Las notas seguidas: inicio, fin, midi, fuerza, si va dentro de la misma sílaba que la anterior, si empieza de
    nuevo tras un silencio, desde dónde hay voz en su sílaba, dónde acaba su vocal y si es la acentuada."""
    voice, shut = {}, {}
    for p, a, b, i, core in reversed(pieces):  # de la vocal hacia atrás, mientras las consonantes tengan voz
        if core:
            voice[i], shut[i] = a, b
        elif i in voice and a < voice[i] and p not in UNVOICED:
            voice[i] = a
        elif i in voice and a < voice[i]:
            voice[i] -= 1e-9
    out, end = [], None
    for i, s in enumerate(syllables):
        for k, (a, b, m) in enumerate(s["notes"]):
            out.append({"a": a, "b": b, "m": m, "vel": s["vel"][k], "inner": k > 0, "fresh": end is None or a - end > REST,
                        "voice": voice[i] if k == 0 else a, "shut": min(b, max(shut[i], a + .03)),
                        "stress": s["stress"], "closes": k + 1 == len(s["notes"])})
            end = b
    for j, n in enumerate(out):
        n["last"] = j + 1 == len(out) or out[j + 1]["fresh"]  # detrás hay silencio
    return out


def _sung(notes, t, style, delivery, rng):
    """Tono de una línea cantada (semitonos) y los instantes en los que cambia de nota."""
    glide, curve, turns = style.glide, np.full(len(t), notes[0]["m"]), []
    rate = rng.uniform(5.2, 5.9)  # cada toma tiene su vibrato
    for j, n in enumerate(notes):
        size, up = n["b"] - n["a"], n["m"] - notes[j - 1]["m"] if j else 0.0
        start = n["voice"]
        if j and n["fresh"]:
            curve += up * (t >= start - .03)
            turns.append((start - .03, n["m"]))
        elif j:
            before = notes[j - 1]["b"] - notes[j - 1]["a"]
            slide = max(.02, min(.045 + .075 * glide + .008 * min(abs(up), 12), .6 * before, .5 * size))
            arrive = n["a"] + (.55 * slide if n["inner"] else .012 + .03 * glide)
            start = arrive - slide
            curve += up * _ramp((t - start) / slide)
            turns.append((start + slide / 2, n["m"]))
            if abs(up) >= 1 and size > .16:  # se pasa un poco y vuelve
                x = np.maximum(t - arrive + .3 * slide, 0) / .045
                curve += np.sign(up) * min(.3, .05 + .035 * abs(up)) * rng.uniform(.6, 1.2) * x * np.exp(1 - x)
        opens = n["fresh"] or (n["stress"] and not n["inner"] and up >= 0 and size > .22 and n["vel"] > .7)
        if opens and (n["fresh"] or rng.random() < .15 + .6 * glide):  # desde abajo
            deep = (.25 + .9 * glide) * rng.uniform(.6, 1.25)
            deep *= (1.0 if n["fresh"] else .7) * (.6 if delivery == "melodic" else 1.0)
            x = t - n["voice"]
            curve -= deep * _ramp((x + .03) / .04) * np.exp(-np.maximum(x, 0) / (.04 + .03 * glide)) * (t < n["b"])
        curve += rng.normal(0, .04 + .06 * style.loose) * _ramp((t - start) / .05) * _ramp((n["b"] - t) / .05)
        if size >= LONG and style.vibrato > 0:
            curve += _vibrato(t, n, style.vibrato, rate + rng.normal(0, .12), rng)
        if n["last"]:
            fall = (.3 + glide * rng.uniform(.6, 1.4)) * (1.3 if delivery == "melodic" else 1.0)
            begin = n["b"] - min(.15, .35 * size)
            until = notes[j + 1]["voice"] - .03 if j + 1 < len(notes) else np.inf
            curve -= fall * np.clip((t - begin) / (n["b"] + .08 - begin), 0, 1.5) ** 1.5 * (t < until)
        elif delivery == "melodic" and n["closes"] and size > .14:  # rapeando, cada sílaba se deja caer
            curve -= rng.uniform(.15, .4) * _ramp((t - n["a"] - .45 * size) / (.5 * size)) * (t < n["b"])
    return curve, turns


def _vibrato(t, n, amount, rate, rng):
    """Entra pasada la mitad de la subida de la nota, crece y se acelera un poco; ancho máximo, un semitono."""
    size = n["b"] - n["a"]
    begin = n["a"] + np.clip(.38 * size, .20, .55)
    grow = np.clip(.45 * (size - (begin - n["a"])), .12, .5)
    depth = amount ** .8 * min(1.0, .4 + (size - LONG) / .9) * rng.uniform(.85, 1.15)
    x = np.maximum(t - begin, 0)
    phase = 2 * np.pi * (rate * x + .12 * x * x)
    shape = _ramp(x / grow) * _ramp((n["b"] + (.05 if n["last"] else -.01) - t) / .08)
    return depth * shape * np.sin(phase) * (1 + .12 * np.sin(phase / 3.3))


def _spoken(notes, t, style, rng, question=False):
    """Tono de una línea rapeada: la nota marca la altura de cada sílaba y la voz se mueve como al hablar. La acentuada
    sube y tiene su punto más alto casi al final; la línea va bajando y cierra abajo (o arriba, si pregunta)."""
    first, last = notes[0]["a"], notes[-1]["b"]
    at, value, turns = [], [], []
    push = 1.0 + 1.2 * style.energy
    for j, n in enumerate(notes):
        base = n["m"] + .7 - 1.5 * (n["a"] - first) / max(.5, last - first) + rng.normal(0, .15)
        size = n["shut"] - n["a"]
        lift = push * rng.uniform(.7, 1.25) * (.6 + .5 * n["vel"]) if n["stress"] else rng.uniform(-.35, .05)
        low = base - .2 if n["stress"] else base + .15
        at += [n["voice"], n["a"] + .15 * size, n["a"] + .8 * size]
        value += [low, low + .35 * lift, base + lift]
        if n["last"]:
            close = rng.uniform(1.8, 2.8) if question and j + 1 == len(notes) else -rng.uniform(1.6, 2.6)
            at.append(n["b"] + .05)
            value.append(base + close)
        if j:
            turns.append((n["a"] - .02, n["m"]))
    curve = np.interp(t, np.maximum.accumulate(at), value)
    w = np.hanning(9)[1:-1]
    return np.convolve(np.pad(curve, 3, mode="edge"), w / w.sum(), "valid"), turns


def retune(curve, t, first, turns, tune):
    """Corrector de afinación: lo que la voz se aparta de la nota se corrige más deprisa cuanto mayor es `tune`. Con 0
    no hace nada y con 1 solo quedan los escalones."""
    note = np.full(len(t), float(first))
    for at, midi in turns:
        note[t >= at] = midi
    if tune <= 0:
        return curve
    wait = .04 * ((1 - tune) / tune) ** 1.3  # s que tarda en corregir
    keep = wait / (wait + STEP)
    off, out, last = 0.0, np.empty(len(t)), 0.0
    for k, x in enumerate(curve - note):
        off = keep * (off + x - last)
        last = x
        out[k] = off
    return note + out


def voiced(pieces, t, tail=TAIL):
    """Dónde lleva voz: en todo menos en las consonantes sordas y en los silencios."""
    on = np.zeros(len(t), bool)
    for p, a, b, _i, _core in pieces:
        if p not in UNVOICED:
            on[(t >= a) & (t < b)] = True
    if pieces[-1][0] not in UNVOICED:
        on[(t >= pieces[-1][2]) & (t < pieces[-1][2] + tail)] = True
    return on


def pitch(syllables, pieces, t, style, delivery, rng, double=False, question=False):
    """Tono (Hz) en cada instante de `t`; 0 donde no hay voz."""
    notes = _notes(syllables, pieces)
    if delivery == "spoken":
        curve, turns = _spoken(notes, t, style, rng, question)
    else:
        curve, turns = _sung(notes, t, style, delivery, rng)
    for p, a, b, _i, core in pieces:
        if not core and p in DIP:
            curve -= DIP[p] * rng.uniform(.7, 1.2) * np.exp(-.5 * ((t - (a + b) / 2) / (.35 * (b - a) + .006)) ** 2)
    curve += (.05 + .04 * style.loose) * _noise(len(t), .4, 2.2, rng) + .022 * _noise(len(t), 3, 9, rng)
    curve = retune(curve, t, notes[0]["m"], turns, style.tune * (.4 if delivery == "spoken" else 1.0))
    if double:  # nadie dobla su voz con la misma afinación exacta, ni con corrector
        curve += rng.choice([-1, 1]) * rng.uniform(.03, .07) + .03 * _noise(len(t), .2, .8, rng)
    return np.where(voiced(pieces, t), 440 * 2 ** ((curve - 69) / 12), 0.0)


# ---------------------------------------------------------------- fuerza
def strength(syllables, pieces, t, style, delivery, rng):
    """Fuerza (dB) en cada instante respecto a una nota normal (vel 0,75): la de cada nota, el arco de la frase y lo que
    crece y mengua por dentro una nota larga."""
    notes = _notes(syllables, pieces)
    first, last = notes[0]["a"], notes[-1]["b"]
    scale = 12 * (.4 + style.energy) * (1.3 if delivery == "spoken" else 1.0)
    at, value = [], []
    for n in notes:
        size, x = n["b"] - n["a"], (n["a"] - first) / max(.5, last - first)
        v = scale * (n["vel"] - .75) + (.6 if n["stress"] else 0) + rng.normal(0, .4)
        v += style.energy * (2.2 * np.sin(np.pi * min(1.0, x * .8 + .15)) - 1.4)  # crece hacia el centro y se va apagando
        if size > .6:
            at += [n["a"], n["a"] + .45 * size, n["b"] - .05]
            value += [v - .4, v + 1.2 * style.energy, v - 1.5]
        else:
            down = 2.5 if delivery == "spoken" else 1.0
            at += [n["a"] + .1 * size, n["b"] - .1 * size]
            value += [v + .3 * down, v - .7 * down]
    curve = np.interp(t, at, value)
    w = np.hanning(9)[1:-1]
    return np.convolve(np.pad(curve, 3, mode="edge"), w / w.sum(), "valid")


# ---------------------------------------------------------------- respiración
def breath_before(start, free, amount, rng, length=3.0):
    """(inicio, duración, nivel en dB) de la respiración antes de una frase cuyo primer sonido es en `start`, con `free`
    segundos libres delante. None si no hay sitio o no toca. Con poco hueco, una bocanada corta; con mucho, el aire que
    pide la frase, y ahí casi nunca falta."""
    dice, rest, extra, level = rng.random(), rng.uniform(.03, .05), rng.uniform(-.02, .05), rng.uniform(-1.5, 1.5)
    rest += .04 * min(1.0, free)
    size = min(free - rest, .20 + .05 * min(length, 5.0) + extra)  # entre coger aire y cantar siempre hay un instante
    if amount <= 0 or size < .13 or dice > .35 + amount + .8 * max(0.0, free - .4):
        return None
    return start - size - rest, size, -31 + 8 * amount + level


def breath_noise(seconds, sr, rng):
    """Una inspiración por la boca, calculada: aire que entra deprisa y se corta al empezar a cantar, con las dos
    resonancias anchas de una boca entreabierta. Valor eficaz 1 en su parte más fuerte."""
    n = int(seconds * sr)
    f = np.fft.rfftfreq(n, 1 / sr)
    mouth = (1500 * rng.uniform(.9, 1.1), 420, 1.0), (3100 * rng.uniform(.93, 1.07), 650, .7)  # centro, ancho, fuerza
    shape = .25 + sum(g / (1 + ((f - c) / w) ** 2) for c, w, g in mouth)
    shape *= 1 / (1 + (450 / np.maximum(f, 1)) ** 4) / (1 + (f / 7000) ** 4)
    y = np.fft.irfft(np.fft.rfft(rng.standard_normal(n)) * shape, n)
    x = (np.arange(n) + .5) / n
    y *= np.sin(np.pi / 2 * np.clip(x / .55, 0, 1)) ** 1.5 * np.clip((1 - x) / .14, 0, 1) ** 1.2
    return (y / np.sqrt(np.mean(y[int(.45 * n): int(.8 * n)] ** 2))).astype(np.float32)
