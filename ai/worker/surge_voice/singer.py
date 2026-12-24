"""Canta una petición entera: partitura -> voz guía -> voz entrenada -> un WAV por parte.

En dos pasadas, para no tener a la vez en memoria las dos redes grandes:
  1. La voz guía canta todas las líneas y se suelta.
  2. Se carga la voz entrenada y cada línea se convierte con el tono de la PARTITURA, no con uno medido, y se escribe.

Cada línea va por su cuenta: lo que sale depende solo de su letra, sus notas, la semilla, su número de toma y el hueco que
tiene delante para respirar, no de cuáles vengan en la petición. Por eso repetir una sola encaja en la canción, y si una
falla las demás siguen adelante.
"""
import contextlib
import errno
import gc
import math
import os
import shutil
import time
import zlib

import numpy as np
from scipy import ndimage, signal

from . import expression as ex
from . import guide as gd
from . import manner
from .autobase import UserError, no_memory, replace
from .natural import _smooth, frame_level
from .wavstream import WavWriter

RATE = 100  # tramas de tono y de fuerza por segundo
CENTER = 60.5  # midi al que se lleva cada línea para la guía: ahí es donde mejor se entiende
FOLLOW = .5  # parte de la melodía que sigue la guía: cuanto menos se aleja de su sitio, mejor se entiende
LEVEL = -20.0  # dBFS de una vocal con una nota normal. El mismo para todas las líneas y partes, para que casen
KEEP = .35  # parte de la diferencia de fuerza entre sílabas que se deja como la dijo la guía
PEAK = .89  # tope de la salida (-1 dB)
PAD = .3  # s de margen al convertir: las líneas ya traen su silencio, no hace falta el segundo entero de RVC
# Menos ruido de la toma que en una conversión normal, porque la guía ya lo trae limpio; y la fuerza de sus sílabas, entera.
NATURAL = {"consonants": .25, "syllables": 1.0}
HUSH = {"double": 4.0, "harmony": 5.0}  # dB menos en las consonantes sordas: dos «s» a destiempo se oyen como un tropiezo
CALM = {"double": .6, "harmony": .6, "adlib": .8}  # vibrato de las voces de apoyo respecto al de la principal
UNKNOWN_GAP = .6  # s de hueco que se suponen delante de la primera línea si no se dice
ROOM = 50_000_000  # bytes que han de quedar libres en el disco además de lo que ocupen las voces
# Semitonos por encima y por debajo de lo que la voz practicó que todavía salen bien. Medido nota a nota: por arriba empieza a
# decir otra vocal («o» por «u»...) entre +13 y +16; por abajo se le rompe el sonido desde -5.
OVER, UNDER = 12.0, 4.0
FORCED = .03  # parte de lo cantado que ha de pasar de ahí para avisar
NOTES = "Do Do# Re Re# Mi Fa Fa# Sol Sol# La La# Si".split()


def seed_of(*what):
    return zlib.crc32("|".join(map(str, what)).encode("utf-8"))


def _mean(notes):
    """Altura media de unas notas [inicio, fin, midi], según lo que dura cada una."""
    return float(np.average([m for _a, _b, m in notes], weights=[b - a for a, b, _m in notes]))


def note_name(midi):
    return "%s%d" % (NOTES[int(round(midi)) % 12], int(round(midi)) // 12 - 1)


# ---------------------------------------------------------------- una línea
class Line:
    """Una línea en una parte, con sus tiempos, su tono y su fuerza ya decididos. Lo demás es cantarla."""

    def __init__(self, data, part, role, style, seed, count=0, before=None):
        """`count`: cuántas veces ha salido ya esta línea en la parte; `before`: segundo en el que acaba la anterior."""
        self.id, self.part, self.role = str(data.get("id", "")), part, role
        self.text = str(data.get("text") or self.id)
        self.delivery = data.get("delivery") if data.get("delivery") in gd.MODES else "sung"
        calm = ex.Style(**dict(vars(style), vibrato=style.vibrato * CALM.get(role, 1.0), soft=CALM.get(role, 1.0)))
        # Los coros de una misma línea comparten guía y tiempos, como un coro ensayado; cada uno, con sus notas y su tono.
        self.key = (seed, role if role == "harmony" else part, self.id, count, int(data.get("take") or 0))
        self.score = ex.read_syllables(data)
        self.syllables = ex.humanize(self.score, calm, self.delivery, self._dice("tiempo"), role == "double")
        self.pieces = gd.timing(self.syllables)
        first, last = self.pieces[0][1], self.pieces[-1][2]
        self.breath, self.air = None, self._dice("aire")
        if role == "lead":
            gap = data.get("gap")  # con unas líneas sueltas, la app dice qué hueco hay de verdad en la canción
            gap = float(gap) if gap is not None else UNKNOWN_GAP if before is None else self.score[0]["notes"][0][0] - before
            # Al repetir solo esta línea, la app cambia el audio desde que ha pasado el 35 % del hueco: el aire va detrás.
            free = .65 * gap - (self.score[0]["notes"][0][0] - first)
            self.breath = ex.breath_before(first, free, calm.breath, self.air, last - first, calm.me)
        begin = min(first, self.breath[0] if self.breath else first) - gd.LEAD
        self.at = math.floor(begin * RATE)  # en tramas de 10 ms desde el principio de la pista: puede ser negativo
        self.frames = math.ceil((last + ex.TAIL + .15) * RATE) - self.at
        self.time = (self.at + np.arange(self.frames) + .5) / RATE
        own = self._dice("tono", part)
        same = seed_of("parecido", seed, self.id, count, self.key[-1])  # sin la parte: las voces de la línea copian de ella lo mismo
        self.pitch = ex.pitch(self.syllables, self.pieces, self.time, calm, self.delivery, own, role == "double",
                              self.text.rstrip().endswith("?"), same)
        self.strength = ex.strength(self.syllables, self.pieces, self.time, calm, self.delivery, own)
        self.open = self._open()
        self.audio = None

    def _dice(self, what, *more):
        """Un azar propio para cada cosa: cambiar una no mueve las demás."""
        return np.random.default_rng(seed_of(what, *self.key, *more))

    @property
    def seconds(self):
        return self.frames / RATE

    @property
    def end(self):
        return self.score[-1]["notes"][-1][1]

    def _open(self):
        """0..1 por trama: dónde suena algo. En los huecos de la línea se calla de verdad: ahí la guía suelta soplos."""
        groups = []
        for p, a, b, _i, _core in self.pieces:
            if groups and a - groups[-1][1] <= ex.REST:
                groups[-1][1:] = b, p
            else:
                groups.append([a, b, p])
        if self.breath:
            groups.append([self.breath[0], self.breath[0] + self.breath[1], "h"])
        on = np.zeros(self.frames)
        for a, b, p in groups:
            tail, soft = (.03, .02) if p in gd.UNVOICED else (ex.TAIL, .12)  # una vocal se apaga; una «s» se corta
            on = np.maximum(on, np.clip(np.minimum((self.time - a + .03) / .02, (b + tail - self.time) / soft), 0, 1))
        return on

    # ------------------------------------------------------------ primera pasada
    def sing_guide(self, guide, voice, memory):
        """La guía canta la línea. `memory`: lo ya cantado, por si otra parte dice lo mismo con los mismos tiempos."""
        middle = _mean([n for s in self.syllables for n in s["notes"]])
        # Un adorno es una sola vocal: si la guía cantara sus notas, cerraría la boca entre una y otra. Ya lo hará el tono.
        song = [dict(s, notes=[[s["notes"][0][0], s["notes"][-1][1], CENTER + FOLLOW * (_mean(s["notes"]) - middle)]])
                for s in self.syllables]
        seed, zero = seed_of("guia", *self.key) & 0x7FFFFFFF, song[0]["notes"][0][0]
        same = seed, str([(s["phones"], s["word"], [round(1000 * (x - zero)) for x in s["notes"][0][:2]]) for s in song])
        if same not in memory:
            groups, n = gd.phrases(song), 0
            for g in groups[:-1]:  # la última vocal de cada trozo deja sitio a las consonantes del siguiente
                n += len(g)
                g[-1]["notes"][-1][1] = min(g[-1]["notes"][-1][1], next(q[1] for q in self.pieces if q[3] == n))
            sung = [guide.sing(g, voice, gd.MODES[self.delivery], seed) for g in groups]
            sung = [(x, start - zero) for x, start in sung]
            if self.role == "harmony":
                memory[same] = sung
        else:
            sung = memory[same]
        y = np.zeros(self.frames * gd.SR // RATE, np.float32)
        for x, start in sung:
            a = round((start + zero - self.at / RATE) * gd.SR)
            x = x[max(0, -a): len(y) - a]
            y[max(0, a): max(0, a) + len(x)] += x
        self.audio = self._shape(y)

    def _shape(self, y):
        """Cada sílaba a su fuerza, silencio en los huecos y la respiración en su sitio."""
        if not np.isfinite(y).all() or np.abs(y).max() < 1e-4:
            raise ValueError("la voz guía no ha dado sonido")
        db = frame_level(y, gd.SR // RATE, gd.SR // 20)[: self.frames]
        cores = [(p, a, b) for p, a, b, _i, core in self.pieces if core]
        at = np.array([(a + b) / 2 for _p, a, b in cores])
        have = np.array([self._inside(db, a, b) for _p, a, b in cores])
        want = LEVEL + np.array([ex.QUIET[p] for p, _a, _b in cores])
        off = np.clip(have - want, np.median(have - want) - 12, np.median(have - want) + 12)
        gain = self.strength - np.interp(self.time, at, off.mean() + (1 - KEEP) * (off - off.mean()))
        for p, a, b, _i, _core in self.pieces:
            if p in gd.UNVOICED:
                gain -= HUSH.get(self.role, 0.0) * ((self.time > a) & (self.time < b))
        fine = np.arange(len(y)) / (gd.SR // RATE) - .5
        y = y * np.interp(fine, np.arange(self.frames), 10 ** (_smooth(gain, 5) / 20) * self.open)
        if self.breath:
            start, size, level = self.breath
            air = ex.breath_noise(size, gd.SR, self.air) * 10 ** ((LEVEL + level) / 20)
            a = max(0, round((start - self.at / RATE) * gd.SR))
            y[a: a + len(air)] += air[: len(y) - a]
        return y.astype(np.float32)

    def _inside(self, db, a, b):
        """Nivel (dB) en el centro de una vocal."""
        k = (self.time > a + .2 * (b - a)) & (self.time < b - .2 * (b - a))
        k = k if k.any() else np.abs(self.time - (a + b) / 2) <= .01
        return float(np.median(db[k]))

    # ------------------------------------------------------------ segunda pasada
    def convert(self, voice, out_sr):
        """La línea con la voz entrenada, a `out_sr`, sin continua y con silencio de verdad fuera de lo cantado."""
        seed = seed_of("voz", self.part, *self.key) & 0x7FFFFFFF
        y = voice.convert(self.audio, gd.SR, self.pitch, self.open, seed, out_sr)
        if not np.isfinite(y).all():
            raise ValueError("la voz entrenada ha dado un sonido dañado")
        y = signal.sosfiltfilt(signal.butter(2, 45, "high", fs=out_sr, output="sos"), y)
        db = frame_level(y, out_sr // RATE, out_sr // 20)[: self.frames]
        cores = [(p, a, b) for p, a, b, _i, core in self.pieces if core]
        off = np.array([self._inside(db - self.strength, a, b) - LEVEL - ex.QUIET[p] for p, a, b in cores])
        self.trim = float(np.clip(off.mean(), -9, 9))  # el mismo nivel en todas las líneas, diga lo que diga el modelo
        # Al convertir se pierde un tercio de la fuerza de cada sílaba: aquí se le devuelve.
        even = (1 - KEEP) * np.clip(off - off.mean(), -8, 8)
        gain = -self.trim - np.interp(self.time, [(a + b) / 2 for _p, a, b in cores], even)
        fine = np.arange(len(y)) / (out_sr // RATE) - .5
        gate = np.minimum(1, 4 * np.interp(fine, np.arange(self.frames), self.open))
        return (y * gate * 10 ** (np.interp(fine, np.arange(self.frames), gain) / 20)).astype(np.float32)


# ---------------------------------------------------------------- la pista
def limit(x, sr, top=PEAK):
    """Baja solo los picos que pasan de `top`, abriendo y cerrando en 5 ms. No recorta."""
    if not len(x) or np.abs(x).max() <= top:
        return x
    w = sr // 200
    need = ndimage.minimum_filter1d(np.minimum(1, top / np.maximum(np.abs(x), 1e-9)), 2 * w + 1)
    return (x * ndimage.uniform_filter1d(need, 2 * w + 1)).astype(np.float32)


@contextlib.contextmanager
def saving(path):
    """Un fallo del disco al guardar una voz, dicho para que se sepa qué ha pasado y qué hacer."""
    try:
        yield
    except OSError as e:
        if e.errno == errno.ENOSPC:
            why = "No queda sitio en el disco para guardar las voces. Libera espacio y vuelve a cantarla."
        elif isinstance(e, PermissionError):
            why = ("No se puede guardar «%s»: otro programa lo tiene abierto o la carpeta está protegida. Ciérralo y vuelve a "
                   "cantarla." % os.path.basename(path))
        else:
            why = ("No se puede guardar «%s» en «%s». Comprueba que es una carpeta donde se puede escribir y vuelve a cantarla."
                   % (os.path.basename(path), os.path.dirname(path)))
        raise UserError(why) from e


class Track:
    """El WAV de una parte, escrito por trozos con las líneas en orden. Lo que puede pisar la siguiente espera en
    memoria. Hasta que no está entero se llama «.part»."""

    def __init__(self, path, sr, seconds):
        self.path, self.sr, self.total = path, sr, int(round(seconds * sr))
        self.done, self.wait, self.peak = 0, np.zeros(0, np.float32), 0.0
        with saving(path):
            os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
            if os.path.exists(path):
                open(path, "r+b").close()  # la de antes: ¿se podrá cambiar luego?
            self.out = WavWriter(path + ".part", sr)

    def _write(self, x):
        if len(x):
            self.peak = max(self.peak, float(np.abs(x).max()))
            with saving(self.path):
                self.out.write(x)
            self.done += len(x)

    def add(self, at, x):
        """Suma una línea que empieza en la muestra `at`."""
        x, at = x[max(0, -at):], max(0, at)
        x, at = x[max(0, self.done - at):], max(at, self.done)
        x = x[: max(0, self.total - at)]
        self._advance(at)
        both = np.zeros(max(len(self.wait), len(x)), np.float32)
        both[: len(self.wait)] = self.wait
        both[: len(x)] += x
        self.wait = limit(both, self.sr)

    def _advance(self, at):
        """Escribe todo lo que va antes de la muestra `at`: lo que esperaba y, si falta, silencio. Nunca pasa del final."""
        at = min(at, self.total)
        n = max(0, min(at - self.done, len(self.wait)))
        self._write(self.wait[:n])
        self.wait = self.wait[n:]
        while self.done < at:
            self._write(np.zeros(min(self.sr, at - self.done), np.float32))

    def finish(self):
        self._advance(self.total)
        with saving(self.path):
            self.out.close()

    def drop(self):
        """Borra lo que haya a medias. En Windows hay que cerrarlo antes."""
        with contextlib.suppress(Exception):
            self.out.close()
        with contextlib.suppress(OSError):
            os.remove(self.path + ".part")


def publish(tracks):
    """Pone su nombre a todas las pistas o a ninguna. Primero se apartan las de antes: si una no se deja (en Windows, porque
    otro programa la tiene abierta), se deshace todo y siguen como estaban."""
    old = [t.path for t in tracks if os.path.exists(t.path)]
    moves = [(p, p + ".antes") for p in old] + [(t.path + ".part", t.path) for t in tracks]
    for k, (a, b) in enumerate(moves):
        try:
            with saving(a.removesuffix(".part")):
                replace(a, b)
        except UserError:
            for back, away in reversed(moves[:k]):
                with contextlib.suppress(OSError):
                    replace(away, back)
            raise
    for p in old:
        with contextlib.suppress(OSError):
            os.remove(p + ".antes")


# ---------------------------------------------------------------- la petición entera
class Singer:
    """Canta una petición. `say(**evento)` cuenta lo que pasa; `half` recibe las pistas a medias, para poder borrarlas
    si se cancela; `seal()` avisa de que se van a guardar todas y ya no se puede parar."""

    def __init__(self, req, say, half=None, seal=lambda: None):
        self.req, self.say, self.half, self.seal = req, say, half if half is not None else [], seal
        self.warnings, self.failures, self.lines = [], [], []
        # La voz trae medido cómo canta (manner.py): encima del estilo de la canción, su manera. Lo que se haya pedido manda.
        self.how = manner.aplicar(req.get("manner"), dict(vars(ex.Style.read(req.get("style")))), req.get("asked") or ())
        self.style = ex.Style.read(dict(self.how["style"], own=self.how["own"]))
        self.out_sr = int(req.get("out_sr") or 48000)
        if self.out_sr % RATE or not 8000 <= self.out_sr <= 192000:
            raise UserError("No se puede cantar a %d Hz. Usa 44100 o 48000." % self.out_sr)
        self.parts = [p for p in req.get("parts") or [] if p.get("lines")]
        names = [str(p.get("id") or "") for p in self.parts]
        files = [p.get("output") and os.path.normcase(os.path.abspath(p["output"])) for p in self.parts]
        if not all(names + files) or len(set(names)) < len(names) or len(set(files)) < len(files):
            raise UserError("Cada voz de la canción necesita un nombre y un archivo solo para ella. Vuelve a crear la canción "
                            "y prueba otra vez.")
        for p in self.parts:
            self._read(p)
        if not self.lines and not self.failures:
            raise UserError("No hay ninguna línea que cantar. Escribe la letra y vuelve a intentarlo.")
        self.seconds = float(req.get("seconds") or max((x.end for x in self.lines), default=0) + 1)

    def _read(self, part):
        seen, before, seed = {}, None, int(self.req.get("seed") or 0)
        for data in sorted(part["lines"], key=_start):
            count = seen.get(data.get("id"), 0)
            seen[data.get("id")] = count + 1
            try:
                line = Line(data, str(part["id"]), part.get("role"), self.style, seed, count, before)
                before = line.end
                self.lines.append(line)
            except (ValueError, TypeError, KeyError, IndexError) as e:
                self._fail(str(data.get("id", "")), str(part["id"]), str(data.get("text") or data.get("id") or ""), e)

    # ------------------------------------------------------------ avisos
    def _line(self, line, state, value):
        self.say(event="line", id=line.id, part=line.part, state=state, value=value)

    def _fail(self, line, part, text, e):
        """Una línea que no sale se avisa y se deja en silencio; las demás siguen."""
        if isinstance(e, UserError):  # no es cosa de esta línea: pasaría en todas
            raise e
        if no_memory(e):
            raise UserError("El ordenador se ha quedado sin memoria. Cierra otros programas y vuelve a cantarla.") from e
        why = str(e).strip().rstrip(".") if isinstance(e, ValueError) and str(e).strip() else "ha fallado el cálculo"
        message = "No se ha podido cantar «%s» en «%s»: %s. Cambia esa línea o vuelve a cantarla sola." % (text, part, why)
        self.failures.append(message)
        self.say(event="line", id=line, part=part, state="error", value=0.0, message=message, detail=repr(e)[:300])

    def _none(self):
        first = self.failures[0]
        return first if len(self.failures) == 1 else "No se ha podido cantar ninguna línea. La primera: " + first

    def _progress(self, stage, value, **more):
        self.say(event="progress", stage=stage, value=round(value, 4), **more)

    # ------------------------------------------------------------ las dos pasadas
    def run(self, open_guide, open_voice):
        try:
            return self._run(open_guide, open_voice)
        finally:  # si todo ha ido bien, ya no queda ninguna
            for track in self.half:
                track.drop()
            self.half.clear()

    def _open(self):
        """Los WAV se abren antes de cantar nada: si no se van a poder guardar, se sabe al momento y no al final."""
        for p in self.parts:
            self.half.append(Track(p["output"], self.out_sr, self.seconds))
        for folder in {os.path.dirname(os.path.abspath(t.path)) for t in self.half}:
            need = sum(3 * t.total for t in self.half if os.path.dirname(os.path.abspath(t.path)) == folder) + ROOM
            if shutil.disk_usage(folder).free < need:
                raise UserError("No queda sitio en el disco para guardar las voces: hacen falta %d MB. Libera espacio y vuelve "
                                "a cantarla." % math.ceil(need / 1e6))

    def _run(self, open_guide, open_voice):
        self._open()
        self._sing_guide(open_guide)
        ready = [x for x in self.lines if x.audio is not None]
        if not ready:
            raise UserError(self._none())
        self._progress("Preparando la voz entrenada", .10)
        voice = open_voice()
        place = self._range(voice.range)
        total, done, out, began = sum(x.seconds for x in ready), 0.0, [], time.monotonic()
        for part, track in zip(self.parts, self.half, strict=True):
            mine, sung = [x for x in ready if x.part == str(part["id"])], 0
            for x in sorted(mine, key=lambda x: x.at):
                self._line(x, "singing", .5)
                sung += self._convert(x, voice, track)
                done += x.seconds
                left = (time.monotonic() - began) * (total - done) / done
                self._progress("Cantando con la voz entrenada", .12 + .86 * done / total, eta=round(left))
            if sung:
                track.finish()
                out.append((track, {"id": str(part["id"]), "output": part["output"], "lines": sung,
                                    "seconds": round(track.total / self.out_sr, 3), "peak": round(track.peak, 4)}))
            else:
                track.drop()
        if not out:
            raise UserError(self._none())
        self.seal()
        publish([track for track, _ in out])  # todas a la vez y al final: si se cancela antes, no cambia ninguna
        self.half.clear()
        self._progress("Terminado", 1.0)
        return {"parts": [o for _, o in out], "warnings": self.failures + self.warnings, "failed": len(self.failures), "manner": self.how["why"], **place}

    def _sing_guide(self, open_guide):
        if not self.lines:
            return
        self._progress("Preparando la voz guía", 0.0)
        guide, memory = open_guide(), {}
        name = self.req.get("guide_voice") or "auto"
        if name != "auto" and name not in guide.voices:
            self.warnings.append("La voz guía «%s» no existe: se ha usado la normal." % name)
            name = "auto"
        total, done = sum(x.seconds for x in self.lines), 0.0
        for x in self.lines:
            self._line(x, "singing", 0.0)
            try:
                x.sing_guide(guide, gd.VOICE if name == "auto" else name, memory)
            except Exception as e:  # noqa: BLE001  (lo que le pase a una línea no para las demás)
                self._fail(x.id, x.part, x.text, e)
            done += x.seconds
            self._progress("Cantando la letra con la voz guía", .02 + .08 * done / total)
        del guide
        memory.clear()
        gc.collect()  # la red ocupa más de 1 GB y ahora viene la otra

    def _convert(self, x, voice, track):
        try:
            y = x.convert(voice, self.out_sr)
        except Exception as e:  # noqa: BLE001
            self._fail(x.id, x.part, x.text, e)
            return 0
        finally:
            x.audio = None
        track.add(x.at * self.out_sr // RATE, y)
        self._line(x, "done", 1.0)
        return 1

    # ------------------------------------------------------------ registro
    def _range(self, known):
        """Dónde cae la canción respecto a lo que la voz practicó al entrenarse, para que la app decida. Cantar más agudo que
        hablando es lo normal: solo se avisa si va tan lejos que la voz se estropea."""
        if not known:
            return {}
        low, high = (round(69 + 12 * math.log2(known[k] / 440), 2) for k in ("low", "high"))
        notes = [(b - a, m) for x in self.lines for s in x.score for a, b, m in s["notes"]]
        total = sum(d for d, _ in notes)

        def outside(low, high, step=0):  # partes de lo cantado que quedan por debajo y por encima
            return sum(d for d, m in notes if m + step < low) / total, sum(d for d, m in notes if m + step > high) / total

        good = low - UNDER, high + OVER
        down, up = outside(*good)
        best = min(range(-12, 13), key=lambda step: (round(sum(outside(*good, step)), 2), abs(step)))
        suggest = 0
        if down + up >= FORCED:
            fits = sum(outside(*good, best)) <= .5 * (down + up)  # si abarca más que la voz, moverla no arregla nada
            suggest = best if fits else 0
            self._warn_range(up >= down, max(up, down), low, high, notes, suggest)
        below, above = outside(low, high)
        return {"range": {"above_share": round(above, 3), "below_share": round(below, 3), "suggest_semitones": suggest,
                          "top_midi": max(m for _, m in notes), "bottom_midi": min(m for _, m in notes),
                          "voice_high_midi": high, "voice_low_midi": low}}

    def _warn_range(self, up, share, low, high, notes, suggest):
        reach, edge = (max(m for _, m in notes), high) if up else (min(m for _, m in notes), low)
        text = "Un %d %% de lo cantado es demasiado %s para esta voz: llega a %s y ella practicó hasta %s. Ahí sonará forzada."
        text %= round(100 * share), "agudo" if up else "grave", note_name(reach), note_name(edge)
        if suggest:
            text += " Prueba a %s la canción %d semitono%s." % (
                "bajar" if suggest < 0 else "subir", abs(suggest), "s" * (abs(suggest) > 1))
        self.warnings.append(text)


def _start(line):
    """Cuándo empieza una línea sin leerla entera: si está mal hecha, que falle luego y sola."""
    try:
        return min(float(n["t"]) for s in line["syllables"] for n in s["notes"])
    except (KeyError, TypeError, ValueError):
        return 0.0
