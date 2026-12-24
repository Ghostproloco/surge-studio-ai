"""Cómo se canta una línea: de las notas de la partitura saca los tiempos, el tono, la fuerza y la respiración.

Solo cuentas, sin modelos ni grabaciones. Todo lo que varía sale de una semilla: con la misma, siempre la misma toma.

Quien canta no va de nota en nota como un teclado: llega a la nueva mientras dice la consonante y está en ella cuando
suena la vocal, se pasa un poco y vuelve, coge los acentos desde abajo, deja el vibrato para el final de las notas
largas y suelta la frase bajando. retune() acerca eso a escalones limpios, como hace un corrector de afinación.

Cada persona hace todo eso a su manera. Si la voz trae medido cómo canta (manner.py), va en Style.own y manda sobre las reglas: cada
nota larga copia el vibrato de una de las suyas de parecida duración, cada paso el de uno de sus pasos de parecido tamaño, y así con las
notas que coge y las que suelta. Lo que no se le ha podido medir se hace como siempre. Sin eso, no cambia nada.
"""
from dataclasses import dataclass, field, fields

import numpy as np

from .guide import UNVOICED, VOWELS

STEP = .01  # s: un valor de tono y de fuerza por trama de la conversión
REST = .12  # s de silencio a partir de los que una nota empieza de nuevo, sin venir de la anterior
LONG = .50  # s: por debajo, una nota nunca lleva vibrato
TAIL = .16  # s que se deja morir la última nota después de su final
HEARD = .75 * TAIL  # s después de su final hasta donde se oye la última nota: ahí acaba de caer
SMOOTH = .608  # parte de un paso de _ramp que va del 10 al 90 %
MEASURED = .012  # s de error al medir dónde empieza una sílaba: eso no es la persona moviéndose
# Lo que baja el tono (semitonos) al cerrar la boca en cada consonante con voz.
DIP = {**dict.fromkeys("bdɡβðɣʝ", .35), **dict.fromkeys("mnɲŋlʎɾjw", .12), "r": .5}
# Lo que suena de menos cada vocal dicha con la misma fuerza (dB): con la boca más cerrada sale menos voz.
QUIET = {"a": 0.0, "e": -1.0, "o": -1.0, "i": -3.0, "u": -3.0}


@dataclass
class Manner:
    """Cómo canta la persona de la voz, en unidades de verdad: segundos, semitonos y dB. None o vacío: no se sabe."""
    longs: tuple = ()          # notas largas suyas: duración, vueltas por segundo, semitonos a cada lado (0: recta), espera y lo que tarda en abrirse
    slides: tuple = ()         # pasos: semitonos que salta, s que tarda (del 10 al 90 %) y semitonos que se pasa
    starts: tuple = ()         # notas tras un silencio: semitonos por debajo (en negativo, por encima) y s que tarda en llegar
    ends: tuple = ()           # finales: semitonos que cae (en negativo, sube) y en cuántos s
    sinks: tuple = ()          # lo mismo en las notas que llevan el vibrato hasta el final
    trust: dict = field(default_factory=dict)   # de 0 a 1, cuánto fiarse de cada lista: lo demás de las veces, la regla de siempre
    off: float = None          # semitonos que se aparta cada nota de su sitio, y lo que tiembla quieta
    still: float = None
    tune: float = None         # corrector de afinación que ya se oye en sus grabaciones: las listas ya lo llevan dentro
    firm: float = None         # 0..1: lo que se recogen su vibrato, sus ataques y sus finales porque se ha pedido un autotune marcado
    lag: float = None          # segundos que va por detrás (+) o por delante (-) del pulso, y lo que se mueve alrededor
    sway: float = None
    apart: float = None        # dB que se llevan unas sílabas de otras, lo que pierde la frase y lo que gana por semitono
    fade: float = None
    lift: float = None
    air: float = None          # respiraciones: en cuántas frases, cuánto duran y su nivel respecto a la voz (dB)
    air_time: float = None
    air_db: float = None
    talk_span: float = None    # rapeando: semitonos entre sílabas, lo que baja la frase, cómo la cierra y a qué velocidad se mueve (semitonos/s)
    talk_drop: float = None
    talk_close: float = None
    talk_move: float = None

    @classmethod
    def read(cls, data):
        """Lo que mande la petición, siempre dentro de lo que puede hacer una persona. None si no trae nada que valga."""
        out, any_ = cls(), False
        for f in fields(cls):
            v = (data or {}).get(f.name)
            if f.name in SHAPES:
                rows = [r for r in v if isinstance(r, (list, tuple)) and len(r) == len(SHAPES[f.name]) and all(_number(x) for x in r)] if isinstance(v, (list, tuple)) else []
                v = tuple(tuple(float(np.clip(x, *lim)) for x, lim in zip(r, SHAPES[f.name])) for r in rows[:64])
            elif f.name == "trust":
                v = {k: float(np.clip(x, 0, 1)) for k, x in v.items() if k in SHAPES and _number(x)} if isinstance(v, dict) else {}
            else:
                v = float(np.clip(v, *LIMITS.get(f.name, (0, 1)))) if _number(v) else None
            if v not in (None, (), {}):
                setattr(out, f.name, v)
                any_ = any_ or f.name != "trust"
        return out if any_ else None

    def like(self, what, size, rng, near=5):
        """Uno de sus casos, de los `near` que más se parecen en tamaño; None si toca la regla de siempre."""
        rows = getattr(self, what)
        if not rows or rng.random() >= self.trust.get(what, 1.0):
            return None
        if size is None:
            return rows[rng.integers(len(rows))]
        key = (lambda r: abs(np.log(r[0] / size))) if what == "longs" else (lambda r: abs(r[0] - size))
        return sorted(rows, key=key)[: min(near, len(rows))][rng.integers(min(near, len(rows)))]


def _number(x):
    return isinstance(x, (int, float)) and not isinstance(x, bool) and np.isfinite(x)


# Lo más que se copia de cada cosa. Coger una nota desde arriba o acabar subiendo, casi nada: suele ser de la consonante, no de quien canta.
SHAPES = {"longs": ((.2, 12), (0, 8.8), (0, 1.6), (0, 3), (0, 2)), "slides": ((-24, 24), (.01, .3), (0, .5)), "starts": ((-.3, 4), (.01, .15)), "ends": ((-.2, 6), (.01, .3)), "sinks": ((0, 6), (.01, .3))}
LIMITS = {"off": (0, .3), "still": (0, .15), "lag": (-.06, .06), "sway": (0, .045), "apart": (0, 8), "fade": (-6, 12), "lift": (-.6, 1.2), "air_time": (.12, .7),
          "air_db": (-48, -14), "talk_span": (.3, 5), "talk_drop": (-3, 7), "talk_close": (-4, 7), "talk_move": (0, 26)}
NOBODY = Manner()


@dataclass
class Style:
    """Manera de cantar, de 0 a 1."""
    glide: float = .3    # ligar las notas y cogerlas desde abajo
    vibrato: float = .3
    tune: float = .3     # 1 = escalones limpios (autotune duro)
    energy: float = .6   # diferencia entre lo fuerte y lo flojo
    breath: float = .4
    loose: float = .2    # apartarse del compás
    soft: float = 1.0    # parte del vibrato de la persona que lleva esta voz: las de apoyo, menos
    own: Manner = None   # cómo canta ella, si se sabe

    @classmethod
    def read(cls, data):
        out = cls()
        for f in fields(cls):
            v = (data or {}).get(f.name)
            if f.name == "own":
                out.own = Manner.read(v) if isinstance(v, dict) else None
            elif isinstance(v, (int, float)) and np.isfinite(v):
                setattr(out, f.name, float(np.clip(v, 0, 1)))
        return out

    @property
    def me(self):
        return self.own or NOBODY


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
    loose, me = style.loose * (.5 if delivery == "spoken" else 1.0), style.me
    begin = [s["notes"][0][0] for s in syllables]
    space = np.diff(begin, prepend=begin[0] - 1, append=begin[-1] + 1)
    late = np.clip(rng.normal(.006, .008), -.012, .022) * loose + (rng.uniform(.001, .006) if double else 0)
    if me.lag is not None:  # va donde va ella: la frase entera un poco detrás o delante
        late = me.lag + rng.normal(0, .004) + (rng.uniform(.001, .006) if double else 0)
    wave = .011 * loose if me.sway is None else .8 * max(0.0, me.sway ** 2 - MEASURED ** 2) ** .5
    x, out = 0.0, []
    for i, s in enumerate(syllables):
        x = .6 * x + rng.normal(0, wave + (.007 if double else 0))
        near = min(space[i], space[i + 1])
        move = (late + x) * (.6 if s["stress"] else 1.0) * min(1.0, max(.3, near / .35))
        most = .12 if me.sway is None and me.lag is None else .22
        move = float(np.clip(move, -most * near, most * near))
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


def _sung(notes, t, style, delivery, rng, same=None):
    """Tono de una línea cantada (semitonos), los instantes en los que cambia de nota y, aparte, lo que se copia de la persona a propósito
    (vibrato, ataques y finales): el corrector de afinación endereza las notas, pero eso no se lo quita. same: semilla con la que se elige qué se
    copia en cada nota, la misma en todas las voces de la línea: si no, el doble acababa cayendo mientras la principal se quedaba arriba."""
    glide, me, curve, turns, free = style.glide, style.me, np.full(len(t), notes[0]["m"]), [], 0.0
    rate = rng.uniform(5.2, 5.9)  # cada toma tiene su vibrato

    def dice(what):
        return rng if same is None else np.random.default_rng([same, j, what])

    for j, n in enumerate(notes):
        size, up = n["b"] - n["a"], n["m"] - notes[j - 1]["m"] if j else 0.0
        start = n["voice"]
        if j and n["fresh"]:
            curve += up * (t >= start - .03)
            turns.append((start - .03, n["m"]))
        elif j:
            before = notes[j - 1]["b"] - notes[j - 1]["a"]
            own = me.like("slides", up, dice(0)) if me.slides and abs(up) >= .8 else None
            slide = max(.02, min(.045 + .075 * glide + .008 * min(abs(up), 12) if own is None else own[1] / SMOOTH, .6 * before, .5 * size))
            arrive = n["a"] + (.55 * slide if n["inner"] else .012 + .03 * glide)
            start = arrive - slide
            curve += up * _ramp((t - start) / slide)
            turns.append((start + slide / 2, n["m"]))
            if abs(up) >= 1 and size > .16:  # se pasa un poco y vuelve
                x = np.maximum(t - arrive + .3 * slide, 0) / .045
                past = min(.3, .05 + .035 * abs(up)) * rng.uniform(.6, 1.2) if own is None else 1.6 * own[2]
                curve += np.sign(up) * past * x * np.exp(1 - x)
        opens = n["fresh"] or (n["stress"] and not n["inner"] and up >= 0 and size > .22 and n["vel"] > .7)
        own = me.like("starts", None, dice(1)) if me.starts and n["fresh"] else None
        if own is not None:  # como coge ella una nota tras respirar
            x = t - n["voice"]
            free = free - _whole(own, .015) * _ramp((x + .03) / .02) * np.exp(-np.maximum(x, 0) / own[1]) * (t < n["b"])
        elif opens and (n["fresh"] or (not me.starts and rng.random() < .15 + .6 * glide)):  # desde abajo
            deep = (.25 + .9 * glide) * rng.uniform(.6, 1.25)
            deep *= (1.0 if n["fresh"] else .7) * (.6 if delivery == "melodic" else 1.0)
            x = t - n["voice"]
            curve -= deep * _ramp((x + .03) / .04) * np.exp(-np.maximum(x, 0) / (.04 + .03 * glide)) * (t < n["b"])
        curve += rng.normal(0, .04 + .06 * style.loose if me.off is None else me.off) * _ramp((t - start) / .05) * _ramp((n["b"] - t) / .05)
        heard = size + (HEARD if n["last"] else 0)
        own = me.like("longs", heard, dice(2)) if me.longs and heard >= LONG else None
        shakes = own is not None and own[2] > 0
        if own is not None:
            free = free + _own_vibrato(t, n, own, heard, style, rng)
        elif size >= LONG and style.vibrato > 0:
            curve += _vibrato(t, n, style.vibrato, rate + rng.normal(0, .12), rng)
        rows = "sinks" if shakes else "ends"
        own = me.like(rows, None, dice(3)) if n["last"] and getattr(me, rows) else None
        if own is not None:  # y como la suelta
            until = notes[j + 1]["voice"] - .03 if j + 1 < len(notes) else np.inf
            free = free - (own[0] if shakes else _whole(own, .005)) * np.exp(-np.maximum(n["b"] + HEARD - t, 0) / own[1]) * (t < until) * (t > n["a"])
        elif n["last"] and not shakes:
            fall = (.3 + glide * rng.uniform(.6, 1.4)) * (1.3 if delivery == "melodic" else 1.0)
            begin = n["b"] - min(.15, .35 * size)
            until = notes[j + 1]["voice"] - .03 if j + 1 < len(notes) else np.inf
            curve -= fall * np.clip((t - begin) / (n["b"] + .08 - begin), 0, 1.5) ** 1.5 * (t < until)
        elif delivery == "melodic" and n["closes"] and size > .14:  # rapeando, cada sílaba se deja caer
            curve -= rng.uniform(.15, .4) * _ramp((t - n["a"] - .45 * size) / (.5 * size)) * (t < n["b"])
    return curve, turns, free


def _whole(like, first):
    """Lo que se aparta de la nota en el borde mismo algo que se ha medido como la media de tres tramas (la primera, a `first` segundos) y que se va
    apagando: cuanto más rápido se apaga, más grande era."""
    deep, tau = like
    return min(5.0, deep / max(.4, float(np.mean(np.exp(-(first + np.arange(3) * .01) / tau)))))


def _own_vibrato(t, n, like, heard, style, rng):
    """El de una nota larga suya: tan ancho, tan rápido y empezando a la misma altura de la nota. Si aquella era recta, esta también. Lo ancho tiene el
    tope del género: el vibrato de una balada, en un trap, sonaría a otra canción."""
    size, rate, depth, wait, grow = like
    if depth <= 0 or rate <= 0:
        return 0.0
    depth = min(depth, .45 + 1.3 * style.vibrato)
    begin = n["a"] + min(wait * min(1.0, heard / size), max(.02, heard - .45))
    grow = min(max(.05, grow), .4 * (n["a"] + heard - begin))
    x = np.maximum(t - begin, 0)
    shape = _ramp(x / grow) * _ramp((n["b"] + (HEARD if n["last"] else -.01) - t) / .06)
    return style.soft * depth * shape * np.sin(2 * np.pi * (rate + rng.normal(0, .08)) * x + rng.choice([0, np.pi]))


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
    first, last, me = notes[0]["a"], notes[-1]["b"], style.me
    at, value, turns = [], [], []
    push = 1.0 + 1.2 * style.energy if me.talk_span is None else 2.0 * me.talk_span  # lo que se mueve su voz entre sílabas
    drop = 1.5 if me.talk_drop is None else me.talk_drop
    for j, n in enumerate(notes):
        base = n["m"] + (.7 if me.talk_drop is None else .47 * drop) - drop * (n["a"] - first) / max(.5, last - first) + rng.normal(0, .15)
        size = n["shut"] - n["a"]
        lift = push * rng.uniform(.7, 1.25) * (.6 + .5 * n["vel"]) if n["stress"] else rng.uniform(-.35, .05)
        if me.talk_span is not None and not n["stress"]:  # entre acento y acento, la voz baja
            lift -= .7 * max(0.0, me.talk_span - .8) * rng.uniform(.4, 1.6)
        low = base - .2 if n["stress"] else base + .15
        at += [n["voice"], n["a"] + .15 * size, n["a"] + .8 * size]
        value += [low, low + .35 * lift, base + lift]
        if n["last"]:
            close = rng.uniform(1.8, 2.8) if question and j + 1 == len(notes) else -rng.uniform(1.6, 2.6)
            if me.talk_close is not None and close < 0:
                close *= me.talk_close / 2.1
            at.append(n["b"] + .05)
            value.append(base + close)
        if j:
            turns.append((n["a"] - .02, n["m"]))
    curve = np.interp(t, np.maximum.accumulate(at), value)
    w = np.hanning(9)[1:-1]
    curve = np.convolve(np.pad(curve, 3, mode="edge"), w / w.sum(), "valid")
    if me.talk_move is not None:
        curve += .045 * max(0.0, me.talk_move - 6) * _noise(len(t), 2, 5, rng)
    return curve, turns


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


def pitch(syllables, pieces, t, style, delivery, rng, double=False, question=False, same=None):
    """Tono (Hz) en cada instante de `t`; 0 donde no hay voz. same: la semilla que comparten las voces de una misma línea."""
    notes, free = _notes(syllables, pieces), 0.0
    if delivery == "spoken":
        curve, turns = _spoken(notes, t, style, rng, question)
    else:
        curve, turns, free = _sung(notes, t, style, delivery, rng, same)
        free = free * (1 - (style.me.firm or 0.0))
    for p, a, b, _i, core in pieces:
        if not core and p in DIP:
            curve -= DIP[p] * rng.uniform(.7, 1.2) * np.exp(-.5 * ((t - (a + b) / 2) / (.35 * (b - a) + .006)) ** 2)
    me, tune = style.me, style.tune
    if me.still is None or delivery == "spoken":
        curve += (.05 + .04 * style.loose) * _noise(len(t), .4, 2.2, rng) + .022 * _noise(len(t), 3, 9, rng)
    else:
        curve += .8 * me.still * _noise(len(t), .4, 2.2, rng) + .9 * me.still * _noise(len(t), 1.5, 5, rng)
    if me.tune is not None and tune <= me.tune + .05:  # el corrector que ya se oye en sus grabaciones no se pone dos veces
        tune = 0.0
    curve = retune(curve, t, notes[0]["m"], turns, tune * (.4 if delivery == "spoken" else 1.0)) + free
    if double:  # nadie dobla su voz con la misma afinación exacta, ni con corrector
        curve += rng.choice([-1, 1]) * rng.uniform(.03, .07) + .03 * _noise(len(t), .2, .8, rng)
    return np.where(voiced(pieces, t), 440 * 2 ** ((curve - 69) / 12), 0.0)


# ---------------------------------------------------------------- fuerza
LIFT, APART = .8, 2.4  # parte de lo medido que no pone ya la guía, y dB que se llevan las sílabas con las reglas de siempre


def strength(syllables, pieces, t, style, delivery, rng):
    """Fuerza (dB) en cada instante respecto a una nota normal (vel 0,75): la de cada nota, el arco de la frase y lo que
    crece y mengua por dentro una nota larga."""
    notes, me = _notes(syllables, pieces), style.me
    first, last = notes[0]["a"], notes[-1]["b"]
    scale = 12 * (.4 + style.energy) * (1.3 if delivery == "spoken" else 1.0)
    if me.apart is not None:  # con las reglas de siempre se llevan APART dB; ella, los suyos
        scale *= float(np.clip(me.apart / APART, .5, 2.2))
    middle = float(np.average([n["m"] for n in notes], weights=[n["b"] - n["a"] for n in notes]))
    at, value = [], []
    for n in notes:
        size, x = n["b"] - n["a"], (n["a"] - first) / max(.5, last - first)
        v = scale * (n["vel"] - .75) + (.6 if n["stress"] else 0) + rng.normal(0, .4)
        v += style.energy * (2.2 * np.sin(np.pi * min(1.0, x * .8 + .15)) - 1.4)  # crece hacia el centro y se va apagando
        if me.lift is not None:  # lo agudo, más fuerte: lo que gana ella por semitono
            v += float(np.clip(LIFT * me.lift * (n["m"] - middle), -4, 4))
        if me.fade is not None:
            v -= float(np.clip(me.fade, -4, 7)) * (x - .5)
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
AIR = 3.0  # dB entre medir el aire por su parte más fuerte respecto al pico de la voz y pedirlo respecto a una vocal normal


def breath_before(start, free, amount, rng, length=3.0, me=NOBODY):
    """(inicio, duración, nivel en dB) de la respiración antes de una frase cuyo primer sonido es en `start`, con `free`
    segundos libres delante. None si no hay sitio o no toca. Con poco hueco, una bocanada corta; con mucho, el aire que
    pide la frase, y ahí casi nunca falta."""
    dice, rest, extra, level = rng.random(), rng.uniform(.03, .05), rng.uniform(-.02, .05), rng.uniform(-1.5, 1.5)
    rest += .04 * min(1.0, free)
    size = min(free - rest, .20 + .05 * min(length, 5.0) + extra)  # entre coger aire y cantar siempre hay un instante
    if me.air_time is not None:
        size = min(free - rest, me.air_time * (.75 + .08 * min(length, 6.0)) + extra)
    chance = .35 + amount + .8 * max(0.0, free - .4) if me.air is None else me.air + .3 * max(0.0, free - .4)
    if amount <= 0 or size < .13 or dice > chance:
        return None
    return start - size - rest, size, (-31 + 8 * amount if me.air_db is None else me.air_db + AIR) + level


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
