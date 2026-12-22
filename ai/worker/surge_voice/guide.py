"""Voz guía: canta en español una letra con las notas y los tiempos que se le mandan.

No llega a oírse tal cual: es lo que entra en la conversión, que le pone el timbre de la voz entrenada y el tono exacto
de la partitura (ver singer.py). Es un lector propio de los pesos de Scylla's Band v4 (Apache-2.0) con LiteRT: solo abre
datos (.tflite y .json) y no ejecuta nada del proyecto original. Siete archivos fijados por tamaño y SHA-256.

  sílabas con sus notas -> timing() -> plan() -> Guide.latents() -> stretch() -> Guide.wave() -> hiccups(), mend()

Reloj: 1 trama = 512 muestras a 24 kHz = 21,33 ms. Una sílaba es un diccionario:
  phones  sonidos: a e i o u  j w  p b t d k g  f s z x ch y  m n ny  l r rr  sh h
  core    posición en phones de la vocal que se sostiene
  word    número de su palabra
  stress  True si es la acentuada
  notes   [[inicio_s, fin_s, midi], ...]: empieza donde suena la VOCAL; varias notas = adorno sobre la misma vocal
"""
import contextlib
import hashlib
import json
import math
import os

from .autobase import UserError, no_memory

try:
    import numpy as np
except ImportError:  # sin el motor instalado, «sing-check» ha de poder decir qué falta
    np = None

SR, HOP, DIM = 24000, 512, 24
FRAME = HOP / SR
URL = "https://huggingface.co/spybyscript/scyllasband/resolve/cb0f338cd85ce3aa86fe00da186cf0b8725407fb/litert/"
FILES = {
    "manifest.json": (51535, "06d5e10d993b0db904ca0be662376e2d12600a9b5981666d5b6c92c7e4a0d80d"),
    "assets/phone_vocab.json": (1793, "83e6457a69948edbd9a94b404c22fd408c263eb0d0b5acaafa4926e994587721"),
    "assets/voices.json": (613, "64b1b317b859e8b98d2802ecc2ff5be7edfcb82d4c641a4aa4a5a4d18fc4841b"),
    "assets/languages.json": (289, "f2af2233d0a1c0dbb6e6236fd57592d12da84262fdd1a336ead1ee83a657e2ae"),
    "litert/vector_context_encoder.tflite": (8189632, "e49814e642a75de994b311f7b6583d375ced216afef89e0f3195e6b25efe5724"),
    "litert/vector_estimator.tflite": (95322672, "23852ad48fd9823335c762c9ff5516d464a34fc2b1d0deaccd3ff4725525ca68"),
    "litert/vocoder.tflite": (44716640, "d4fff14f8ac9078fd7df504340562147229ec14a69779231861ba76ee732982d"),
}
CHECKED = "comprobado.json"  # apunte de lo ya comprobado, para no leer 148 MB en cada arranque
CONTRACT = "scyllasband_measured_controls_v4"
VOICE = "ariadne"  # la que mejor se entiende (7 de 92 palabras mal); sirve de guía para voces graves y agudas

SIL = "<sil>"
BOXES = (128, 192, 256, 320, 384, 448, 512, 768)  # tramas que admite cada grafo: se usa el menor en el que quepa
VOWELS, UNVOICED = frozenset("aeiou"), frozenset("ptkfθsxʃh")
# Del alfabeto de la partitura al de la red (el resto se escribe igual). La g es ɡ (U+0261), no la del teclado.
IPA = {"g": ["ɡ"], "ny": ["ɲ"], "r": ["ɾ"], "rr": ["r"], "y": ["ʝ"], "z": ["θ"], "ch": ["t", "ʃ"], "sh": ["ʃ"]}
# Lo que dura cada consonante cantada con calma (s). Si la nota es corta se encogen todas a la vez.
LENGTH = {**dict.fromkeys("ptkbdɡ", .075), **dict.fromkeys("fθsxʃh", .095), **dict.fromkeys("mnɲŋlʎʝ", .065),
          **dict.fromkeys("βðɣ", .055), **dict.fromkeys("jw", .080), **dict.fromkeys("ɪʊ", .070), "ɾ": .035, "r": .085}
OTHER = .09  # vocales que no se sostienen
MODES = {"sung": "sung", "melodic": "sung", "spoken": "rap"}  # entrega de la línea -> modo de la red
LEAD, TAIL = .20, 12  # silencio de cabeza (s) y tramas de cola de cada frase
SHARE = .5  # las consonantes nunca se llevan más de esta parte de una nota
CLOSED = 6.0  # dB que ha de caer una vocal a la mitad para darla por cortada
LONGEST = 1.5  # s: con vocales más largas la red se inventa sílabas; lo que falta se repone en los latentes
ODD, TAKES = .12, 4  # s que puede sonar otra vocal dentro de una sostenida, y cuántas veces se canta la frase para evitarlo
# Cómo suena cada vocal en la voz «ariadne» (ver color()): para saber si en «vuelve» se oye la «e» o sigue la «u».
COLORS = {k: np.array(v) for k, v in {
    "a": [.27, -.24, -.57, -1.41, -.57, .14, .58, -1.15, .33, .29, .19, .47, .12, -.26, -.47, .20],
    "e": [-.10, -.32, .48, 1.11, -.50, -1.08, -.02, -1.12, -.18, -.89, -.60, -.32, .24, -.02, -.27, .62],
    "i": [-.70, .67, 2.16, 1.10, -.54, -.68, 1.09, -1.19, -.34, -.50, -.05, -.58, -.47, -.00, -.33, .11],
    "o": [.59, 1.09, .71, -1.65, -.94, -.84, .14, -.44, -.13, .37, -.85, -.33, -.21, -.40, .23, .41],
    "u": [.53, 1.98, 1.23, -.45, .20, -1.49, -.37, -.82, -.66, -.04, -.83, -.11, -.06, -.01, .10, .14],
}.items()} if np else {}


# ---------------------------------------------------------------- archivos
def fingerprint(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def broken(folder):
    """Archivos que faltan o que no son los de la lista. La huella de cada uno se calcula una sola vez: mientras no
    cambien su tamaño ni su fecha, vale lo apuntado."""
    note = os.path.join(folder, CHECKED)
    try:
        with open(note, encoding="utf-8") as f:
            seen = json.load(f)
        seen = seen if isinstance(seen, dict) else {}
    except (OSError, ValueError):
        seen = {}
    out, fresh = [], {}
    for name, (size, sha) in FILES.items():
        path = os.path.join(folder, *name.split("/"))
        try:
            st = os.stat(path)
        except OSError:
            out.append(name)
            continue
        mark = [st.st_size, st.st_mtime_ns, sha]
        if st.st_size == size and (seen.get(name) == mark or fingerprint(path) == sha):
            fresh[name] = mark
        else:
            out.append(name)
    if fresh != seen:
        try:
            with open(note + ".tmp", "w", encoding="utf-8") as f:
                json.dump(fresh, f)
            os.replace(note + ".tmp", note)
        except OSError:
            pass  # carpeta de solo lectura: se comprobará otra vez la próxima
    return out


# ---------------------------------------------------------------- de sílabas a sonidos con tiempos
def sounds(syllables):
    """Por sílaba: (ataque, vocal, final) en el alfabeto de la red, con las b d g suaves donde tocan y la n que se
    acomoda a la consonante siguiente («tengo», «un beso»)."""
    out, before, end = [], None, None
    for k, s in enumerate(syllables):
        if end is not None and s["notes"][0][0] - end > .15:
            before = None  # detrás de un silencio la consonante vuelve a ser fuerte
        end = s["notes"][-1][1]
        near = k + 1 < len(syllables) and syllables[k + 1]["notes"][0][0] - end <= .15
        follows = syllables[k + 1]["phones"][0] if near else ""
        f, core = [], 0
        for i, p in enumerate(s["phones"]):
            if i == s["core"]:
                core = len(f)
            f += IPA.get(p, [p])
        after = f[1:] + IPA.get(follows, [follows])[:1]
        for i, p in enumerate(f):
            if before is not None and before not in "mnɲŋ":
                p = {"b": "β", "ɡ": "ɣ", "d": "d" if before == "l" else "ð"}.get(p, p)
            if p == "n":
                p = "ŋ" if after[i] in ("k", "ɡ", "x") else "m" if after[i] in ("p", "b", "m") else "n"
            if i > core and p in "jw":
                p = {"j": "ɪ", "w": "ʊ"}[p]
            f[i] = before = p
        out.append((f[:core], f[core], f[core + 1:]))
    return out


def _natural(phones):
    return sum(LENGTH.get(p, OTHER) for p in phones)


def _squeeze(syllables, parts):
    """Cuánto se encogen las consonantes de cada sílaba para no comerse las notas: (las de ataque, las del final)."""
    n = len(parts)
    onset, coda = [1.0] * n, [1.0] * n
    for i in range(n):
        size = syllables[i]["notes"][-1][1] - syllables[i]["notes"][0][0]
        own = _natural(parts[i][2])
        last = i + 1 == n
        gap = 1e9 if last else .9 * max(0.0, syllables[i + 1]["notes"][0][0] - syllables[i]["notes"][-1][1])
        ahead = 0.0 if last else _natural(parts[i + 1][0])  # el ataque de la siguiente suena antes de su nota
        if own + max(0.0, ahead - gap) <= SHARE * size:
            continue
        if ahead <= gap:
            coda[i] = SHARE * size / own
        else:
            coda[i] = onset[i + 1] = min(1.0, (SHARE * size + gap) / (own + ahead))
    return onset, coda


def timing(syllables):
    """[(sonido, inicio, fin, sílaba, es_la_vocal)]. La vocal empieza clavada en su nota: las consonantes de ataque van
    ANTES del golpe, en el hueco que haya o quitándole ese tiempo a la vocal anterior."""
    parts = sounds(syllables)
    onset, coda = _squeeze(syllables, parts)
    out = []
    for i, (before, core, after) in enumerate(parts):
        start, end = syllables[i]["notes"][0][0], syllables[i]["notes"][-1][1]
        t = start - _natural(before) * onset[i]
        for p in before:
            out.append((p, t, t + LENGTH.get(p, OTHER) * onset[i], i, False))
            t = out[-1][2]
        if i + 1 < len(parts):
            end = min(end, syllables[i + 1]["notes"][0][0] - _natural(parts[i + 1][0]) * onset[i + 1])
        t = end - _natural(after) * coda[i]
        out.append((core, start, t, i, True))
        for p in after:
            out.append((p, t, t + LENGTH.get(p, OTHER) * coda[i], i, False))
            t = out[-1][2]
    return out


def plan(syllables, longest=LONGEST):
    """Todo lo que pide la red, en tramas. Se redondean las fronteras, no las duraciones: así no se acumula error."""
    pieces = timing(syllables)
    t0 = pieces[0][1] - LEAD
    at = round((pieces[0][1] - t0) / FRAME)
    tokens, size, words, word = [SIL], [at], [], syllables[pieces[0][3]]["word"]
    for p, start, end, i, core in pieces:
        start, end = round((start - t0) / FRAME), round((end - t0) / FRAME)
        if syllables[i]["word"] != word:  # entre palabras va un silencio, de 0 tramas si van ligadas
            word = syllables[i]["word"]
            tokens.append(SIL)
            size.append(max(0, start - at))
            at += size[-1]
            words.append(len(tokens))
        elif start > at and size[-1]:  # silencio dentro de una palabra: se alarga lo anterior
            size[-1] += start - at
            at = start
        if core and syllables[i]["stress"]:
            tokens.append("ˈ")
            size.append(0)
        end = max(at + 1, end)
        tokens.append(p)
        size.append(end - at)
        at = end
    tokens.append(SIL)
    size.append(TAIL)
    phone = np.repeat(np.arange(len(tokens)), size)
    middle = t0 + (np.arange(len(phone)) + .5) * FRAME
    notes = [tuple(n) for s in syllables for n in s["notes"]]
    note = np.full(len(phone), -1)
    for j, (a, b, _midi) in enumerate(notes):
        note[(middle >= a) & (middle < b)] = j
    keep, cuts = _shorten(tokens, phone, note, int(longest / FRAME))
    phone, note = phone[keep], note[keep]
    melody = np.zeros((len(phone), 3), np.float32)
    for j, (_a, _b, midi) in enumerate(notes):
        k = np.flatnonzero(note == j)
        melody[k, 0] = (midi - 60) / 24
        melody[k, 1] = (np.arange(len(k)) + .5) / max(1, len(k))
        melody[k, 2] = 1
    return {"tokens": tokens, "words": words, "size": np.bincount(phone, minlength=len(tokens)).tolist(), "melody": melody,
            "cuts": cuts, "pieces": pieces, "t0": t0}


def _shorten(tokens, phone, note, most):
    """Tramas que se quedan y [(posición, tramas quitadas)] de cada vocal que pasa de `most` en una misma nota."""
    keep, cuts, i, gone = np.ones(len(phone), bool), [], 0, 0
    while i < len(phone):
        j = i
        while j < len(phone) and phone[j] == phone[i] and note[j] == note[i]:
            j += 1
        if tokens[phone[i]] != SIL and j - i > most:
            a = i + int(.6 * most)
            b = j - (most - int(.6 * most))
            keep[a:b] = False
            cuts.append((a - gone, b - a))
            gone += b - a
        i = j
    return keep, cuts


def stretch(latents, cuts, swing=22):
    """Devuelve a las vocales largas el tiempo quitado, yendo y viniendo por su parte estable (sin saltos)."""
    index, last = [], 0
    for at, size in cuts:
        index += range(last, at)
        turns = max(1, math.ceil(size / (2 * swing)))
        f = (np.arange(size) + 1) / (size + 1) * turns
        index += (at - np.round((1 - np.abs(2 * (f % 1) - 1)) * size / (2 * turns)).astype(int)).tolist()
        last = at
    return latents[:, np.array(index + list(range(last, latents.shape[1])), int)]


def _mouth(audio):
    """Nivel (dB) entre 500 y 3500 Hz en cada trama, promediado con sus vecinas: baja cuando se cierra la boca."""
    z = np.lib.stride_tricks.sliding_window_view(np.pad(audio, HOP // 2), 2 * HOP)[::HOP] * np.hanning(2 * HOP)
    low, high = (round(f * 2 * HOP / SR) for f in (500, 3500))
    level = 10 * np.log10((np.abs(np.fft.rfft(z)[:, low:high]) ** 2).sum(axis=1) + 1e-9)
    return np.convolve(np.pad(level, 1, mode="edge"), np.ones(3) / 3, "valid")


def hiccups(audio, pieces, t0):
    """Vocales sostenidas en las que la red cierra la boca a medias y vuelve a abrirla, que se oye como otra sílaba
    («ma-pa-no» en vez de «maaano»): [(primera y última trama de la vocal, primera y última del bache)]."""
    level, out = _mouth(audio), []
    for _p, start, end, _i, core in pieces:
        first, last = round((start - t0) / FRAME) + 2, min(len(level), round((end - t0) / FRAME) - 2)
        if not core or last - first < 8:
            continue
        v = level[first:last]
        deep = np.minimum(np.maximum.accumulate(v), np.maximum.accumulate(v[::-1])[::-1]) - v
        a = b = int(np.argmax(deep))
        if deep[a] > CLOSED:
            edge = max(1.5, .25 * deep[a])
            while a > 0 and deep[a - 1] > edge:
                a -= 1
            while b + 1 < len(v) and deep[b + 1] > edge:
                b += 1
            out.append((first, last, first + a, first + b + 1))
    return out


def color(audio, times, poles=12, size=16):
    """Timbre en cada instante: cepstro de la envolvente (predicción lineal hasta 5 kHz). No depende de la nota."""
    n, k = int(.03 * SR), 2048 * 5000 // SR + 1
    x = np.pad(audio.astype(np.float64), n)
    at = np.clip((np.asarray(times) * SR).astype(int) + n // 2, 0, len(x) - n)
    power = np.abs(np.fft.rfft(x[at[:, None] + np.arange(n)] * np.hamming(n), 2048, axis=1)[:, :k]) ** 2
    power *= np.abs(1 - .95 * np.exp(-1j * np.linspace(0, np.pi, k))) ** 2  # realza los agudos: ahí están los formantes
    r = np.fft.irfft(power, axis=1)[:, : poles + 1]
    r[:, 0] = r[:, 0] * 1.0005 + 1e-9
    a, error = np.eye(1, poles + 1).repeat(len(r), 0), r[:, 0].copy()
    for i in range(1, poles + 1):
        q = -(a[:, :i] * r[:, i:0:-1]).sum(1) / error
        a[:, 1: i + 1] += q[:, None] * a[:, i - 1:: -1]
        error *= 1 - q * q
    c = np.zeros((len(r), size + 1))
    for m in range(1, size + 1):
        c[:, m] = -(a[:, m] if m <= poles else 0) - sum(j / m * c[:, j] * a[:, m - j] for j in range(max(1, m - poles), m))
    return c[:, 1:] * np.arange(1, size + 1) ** .6


def odd(audio, pieces, t0):
    """Cuánto rato (s) suena otra vocal dentro de una sostenida: la peor de la frase. La red estira a veces la «u» de «vuelve»
    casi toda la nota («vuuuelve»), o canta «suaena»."""
    worst, own = 0, list(COLORS)
    for p, start, end, _i, core in pieces:
        if not core or end - start < .25:
            continue
        heard = color(audio, np.arange(start + .06, start + .9 * (end - start), .005) - t0)
        heard = np.lib.stride_tricks.sliding_window_view(np.pad(heard, ((3, 3), (0, 0)), mode="edge"), 7, axis=0).mean(-1)
        far = np.array([np.linalg.norm(heard - c, axis=1) for c in COLORS.values()])
        worst = max(worst, np.count_nonzero(far.argmin(0) != own.index(p)))
    return .005 * worst


def mend(latents, first, last, a, b):
    """Rehace las tramas a..b de una vocal con las de su lado más largo, yendo y viniendo desde el borde."""
    left, right = a - first, last - b
    turn = np.arange(b - a, 0, -1) if right >= left else np.arange(1, b - a + 1)
    turn = np.abs((turn - 1) % (2 * max(left, right)) - max(left, right) + .5) - .5  # de ida y vuelta, sin salirse
    turn = (max(left, right) - 1 - turn).astype(int)
    out = latents.copy()
    out[:, a:b] = latents[:, b + turn if right >= left else a - 1 - turn]
    return out


def phrases(syllables, most=9.0):
    """Corta una línea que no cabe de una vez: en el silencio o el cambio de palabra más centrado."""
    first, last = syllables[0]["notes"][0][0], syllables[-1]["notes"][-1][1]
    if last - first <= most:
        return [syllables]
    middle = (first + last) / 2

    def cost(i):
        a, b = syllables[i - 1]["notes"][-1][1], syllables[i]["notes"][0][0]
        same = syllables[i]["word"] == syllables[i - 1]["word"]
        return abs((a + b) / 2 - middle) - min(2.0, 6 * (b - a)) + (last if same else 0.0)

    k = min(range(1, len(syllables)), key=cost, default=0)
    return phrases(syllables[:k], most) + phrases(syllables[k:], most) if k else [syllables]


# ---------------------------------------------------------------- la red
class Guide:
    """La red, abierta. No se puede usar desde dos hilos a la vez. Para soltar su memoria basta con dejar de usarla."""

    def __init__(self, folder, threads=2):
        from ai_edge_litert.interpreter import Interpreter

        self._interpreter, self.folder, self.threads = Interpreter, folder, max(1, int(threads))
        self.manifest = self._json("manifest.json")
        if self.manifest["controls"]["graph_input_contract"] != CONTRACT:
            raise UserError("Los archivos de la voz guía son de otra versión. Vuelve a descargarlos.")
        self.phones = self._json("assets/phone_vocab.json")["token_to_id"]
        self.voices = {v["id"]: v["index"] for v in self._json("assets/voices.json")}
        self.spanish = {v["id"]: v["index"] for v in self._json("assets/languages.json")}["es"]
        self.modes = self.manifest["controls"]["delivery_modes"]["ids"]
        self._files, self._graphs = {}, {}

    def _json(self, name):
        with self._whole(), open(os.path.join(self.folder, *name.split("/")), encoding="utf-8") as f:
            return json.load(f)

    def _open(self, name):
        path = os.path.join(self.folder, *name.split("/"))
        if path.isascii():
            return self._interpreter(model_path=path, num_threads=self.threads)
        # En Windows puede no abrir rutas con tildes o eñes (C:\Users\Iñigo): se le da el contenido ya leído.
        with open(path, "rb") as f:
            return self._interpreter(model_content=f.read(), num_threads=self.threads)

    @contextlib.contextmanager
    def _whole(self):
        """Un archivo que no se deja abrir está dañado aunque tamaño y fecha sean los de siempre: se olvida lo apuntado para
        que «sing-check» vuelva a mirar las huellas y diga cuál hay que bajar."""
        try:
            yield
        except (ValueError, RuntimeError, OSError) as e:
            if no_memory(e):
                raise
            with contextlib.suppress(OSError):
                os.remove(os.path.join(self.folder, CHECKED))
            raise UserError("La voz guía está dañada. Vuelve a descargarla.") from e

    def _ready(self, part):
        """(ejecutor, entradas) de un grafo."""
        where = part["artifacts"]["litert"]
        if where["path"] not in self._files:
            self._files[where["path"]] = self._open(where["path"])
        runner = self._files[where["path"]].get_signature_runner(where["signature"])
        has = runner.get_input_details()
        # Si el archivo trae las entradas como args_0, args_1..., el orden bueno es el del manifiesto.
        keys = part["inputs"]
        if not all(n in has for n in keys):
            keys = sorted(has, key=lambda k: int(k.rsplit("_", 1)[-1]))
        return runner, [(k, n, has[k]["dtype"], tuple(has[k]["shape"])) for k, n in zip(keys, part["inputs"], strict=True)]

    def run(self, graph, **values):
        """Ejecuta un grafo. Tipos y formas exactos: la red no admite otros."""
        if graph not in self._graphs:
            with self._whole():
                self._graphs[graph] = self._ready(self.manifest["components"][graph])
        runner, inputs = self._graphs[graph]
        out = runner(**{k: np.asarray(values[n], kind).reshape(shape) for k, n, kind, shape in inputs})
        return np.asarray(next(iter(out.values())))

    def _marks(self, tokens, words, size):
        """Lo que la red recibe por trama además del sonido: principio de palabra, acento, fase y duración."""
        size = np.asarray(size)
        n, end = int(size.sum()), np.cumsum(size)
        start = end - size
        edge, accent = np.zeros(n, int), np.zeros(n, int)

        def heard(k):
            return next((j for j in range(k, len(tokens)) if size[j]), None)

        for i, t in enumerate(tokens):
            j = heard(i + 1) if t == "ˈ" else None
            if j is not None:
                accent[start[j]:end[j]] = 1
        for i in words:
            j = heard(i)
            if j is not None and tokens[j] != SIL:
                edge[start[j]:end[j]] = len(self.phones)
        length = np.repeat(size, size)
        return {"expanded_boundary_event_ids": edge, "expanded_modifier_event_ids": accent,
                "expanded_phone_phase": (np.arange(n) - np.repeat(start, size) + .5) / length,
                "expanded_phone_log_duration": np.log1p(length), "expanded_sentence_type_ids": np.zeros(n, int)}

    def latents(self, p, voice=VOICE, mode="sung", seed=1, steps=4):
        """La frase planificada, en los latentes de la red [24, tramas]."""
        tokens, size = p["tokens"], p["size"]
        unknown = [t for t in tokens if t not in self.phones]
        if unknown:
            raise ValueError("la voz guía no sabe pronunciar «%s»" % unknown[0])
        ids, n = [self.phones[t] for t in tokens], int(sum(size))
        if n > BOXES[-1] or len(ids) > 512:
            raise ValueError("es demasiado larga para cantarla de una vez")
        box, wide = next(b for b in BOXES if b >= n), next(a for a in (128, 256, 512) if a >= len(ids))

        def fill(v, m):
            v = np.asarray(v)
            return np.concatenate([v, np.zeros((m - len(v), *v.shape[1:]), v.dtype)])[None]

        context = self.run("vector_context_encoder" + ("" if wide == 512 else "_%d" % wide),
                           span_context_phone_ids=fill(ids, wide), span_context_segment_ids=fill([1] * len(ids), wide),
                           span_context_mask=fill([True] * len(ids), wide))
        inputs = {k: fill(v, box) for k, v in self._marks(tokens, p["words"], size).items()}
        inputs.update(expanded_phone_ids=fill(np.repeat(ids, size), box), latent_mask=fill([True] * n, box),
                      expanded_melody=fill(p["melody"], box), span_context_hidden=context,
                      voice_id=[self.voices[voice]], language_id=[self.spanish], delivery_mode_id=[self.modes[mode]],
                      delivery_values=np.zeros((1, 5)), delivery_present=np.zeros((1, 5), bool),
                      prefix_latents=np.zeros((1, DIM, 96)), prefix_mask=np.zeros((1, 96), bool))
        graph = "vector_estimator_first_%d" % box
        graph = graph if graph in self.manifest["components"] else "vector_estimator_%d" % box
        x = np.zeros((1, DIM, box), np.float32)
        x[0, :, :n] = np.random.default_rng(seed).standard_normal((DIM, n))
        for k in range(steps):
            x = (x + self.run(graph, noise=x, time=[k / steps], **inputs) / steps) * inputs["latent_mask"][:, None]
        return x[0, :, :n]

    def wave(self, latents, voice=VOICE, margin=16):
        """De latentes a audio. Si la frase no cabe en el grafo mayor, por ventanas con margen a cada lado."""
        n, i = latents.shape[1], 0
        out = np.zeros(n * HOP, np.float32)
        while i < n:
            a, b = max(0, i - margin), min(n, i + BOXES[-1] - 1 - 2 * margin)
            j = n if b == n else b - margin
            box = next(c for c in BOXES if c >= b - a + 1)  # una trama de más: el último salto sale corto
            x = np.zeros((1, DIM, box), np.float32)
            x[0, :, : b - a] = latents[:, a:b]
            y = self.run("vocoder_%d" % box, latents=x, latent_mask=(np.arange(box) < b - a)[None],
                         voice_id=[self.voices[voice]], language_id=[self.spanish], emotion_id=[0]).reshape(-1)
            out[i * HOP: j * HOP] = y[(i - a) * HOP: (j - a) * HOP]
            i = j
        return out

    def sing(self, syllables, voice=VOICE, mode="sung", seed=1):
        """Una frase: (audio a 24 kHz, segundo en el que empieza). Si en una vocal sostenida suena otra, se canta otra vez
        y se queda la mejor. Con la misma semilla sale siempre lo mismo."""
        best = None
        for k in range(TAKES):
            y, t0, pieces = self._take(syllables, voice, mode, (seed + 7919 * k) & 0x7FFFFFFF)
            bad = odd(y, pieces, t0) if voice == VOICE else 0.0
            if best is None or bad < best[0]:
                best = bad, y, t0
            if bad <= ODD:
                break
        return best[1:]

    def _take(self, syllables, voice, mode, seed):
        """Fuera de la letra la red puede soltar un soplo o una sílaba suelta: ahí se calla."""
        p = plan(syllables)
        x = stretch(self.latents(p, voice, mode, seed), p["cuts"])
        y = self.wave(x, voice)
        for _ in range(3):  # casi nunca hace falta más de una vez
            bad = hiccups(y, p["pieces"], p["t0"])
            if not bad:
                break
            for hole in bad:
                x = mend(x, *hole)
            y = self.wave(x, voice)
        t = np.arange(len(y)) / SR + p["t0"]
        first, last = p["pieces"][0][1] - .04, syllables[-1]["notes"][-1][1] + .25
        return (y * np.clip((t - first) / .03, 0, 1) * np.clip((last - t) / .08, 0, 1)).astype(np.float32), p["t0"], p["pieces"]
