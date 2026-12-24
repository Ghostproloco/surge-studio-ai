"""Voz automatica: de una lista de audios a una voz entrenada, sin que haya que hacer nada mas (RICJURAM STUDIOS).

Encadena: medir el ordenador, escuchar los audios, limpiar la voz, elegir las
mejores frases, preparar el dataset, entrenar y exportar.

Lo que manda en el diseno es que se pueda cortar en cualquier momento (pausa,
cierre de la app, apagon) y seguir donde estaba:
- auto.json guarda en que punto va todo. Se escribe entero en otro archivo y se
  cambia de golpe, asi que nunca queda a medias.
- La limpieza va por bloques de un minuto. Un bloque esta hecho si existe su
  archivo de frases, que es lo ultimo que se escribe. Lleva una clave con todo
  lo que influye en el: si cambia una opcion, solo se repite lo que cambia.
- Los originales solo se abren para leer.

No hace falta limpiar tres horas para sacar quince minutos: los bloques se cogen
por turnos (uno de cada audio, repartidos por todo el) y se para al llegar a lo
que hace falta. Tras la primera vuelta se mira cuanta gente habla, para preguntar
al principio y no al final.

Una voz terminada se puede mejorar: de cada audio que se anade se limpia su parte
aunque ya hubiera voz de sobra, y se entrena otra vez con todo. Lo que no se hace
es cambiarla por una peor: si con los mismos audios se pide menos calidad, se queda
como estaba.

Aqui no se sabe nada de modelos: eso llega en 'tools' (commands_auto.py), una capa
fina sobre las ordenes que el trabajador ya tenia.
"""
import contextlib
import errno
import math
import os
import shutil
import time

import numpy as np

from . import bars, clean, manner, pick
from .autobase import (card_failed, EngineError, Need, Paused, Stop, UserError, check_consent, clock, consent_for_model, eta_text, file_name, free_path, human_time,
                       key_of, minutes_text, no_memory, now_iso, only_one, read_json, replace, write_json)
from .wavstream import WavError, WavReader, WavWriter, wav_info

FORMAT = 1         # de auto.json
CLEAN_VERSION = 4  # subirla si cambia la limpieza o la nota de las frases: obliga a rehacer los bloques. 2: las canciones se puntuan como canciones. 3: en ellas,
# lo recortado resta menos, que suele ser el bombo. 4: se repasa lo que dejan las dos redes (mend.py) y la nota dice cuanto se ha estropeado
MENDED = 4         # lo que se separo con las dos redes antes de esta version sale ahora bastante mejor: se rehace al mejorar la voz
STILL_GOOD = 2     # lo limpiado desde esta version sigue valiendo: rehacerlo por una nota algo mejor serian horas con el procesador
DEAD_CARD = ("La tarjeta gráfica ha dejado de responder. Reinicia el ordenador y dale a seguir: lo hecho no se pierde. Si se repite, actualiza su "
             "controlador o elige «CPU» en Voice Lab, pestaña Motor.")

PHASES = (
    ("measure", "Midiendo tu ordenador"),
    ("analyze", "Escuchando tus audios"),
    ("clean", "Limpiando la voz"),
    ("pick", "Eligiendo las mejores frases"),
    ("dataset", "Preparando el entrenamiento"),
    ("train", "Entrenando la voz"),
    ("export", "Guardando la voz"),
)
PHASE_NAMES = tuple(p for p, _ in PHASES)

# Cuanto audio limpio se busca y cuantas vueltas como mucho. El entrenador puede parar antes si la voz ya no mejora.
QUALITIES = {
    "fast": {"label": "Rápida", "minutes": 5, "epochs": 40},
    "good": {"label": "Buena", "minutes": 15, "epochs": 80},
    "best": {"label": "La mejor", "minutes": 40, "epochs": 150},
}
# En un ordenador rapido (una tarjeta) dar mas vueltas son minutos, y el entrenador para solo cuando la voz ya no mejora: hasta 2,5 veces mas
# si cada paso tarda la quinta parte de medio segundo o menos. Con el procesador se queda como esta, que ya son horas.
FAST_STEP, MORE_EPOCHS = 0.5, 2.5
_QUALITY_NAMES = {"rapida": "fast", "rápida": "fast", "buena": "good", "la mejor": "best", "mejor": "best"}

MIN_SECONDS = 60.0           # por debajo no hay entrenamiento posible (el mismo minimo que ya usa la app)
ASK_SECONDS = 180.0          # por debajo se pregunta si seguir
RECOMMENDED_SECONDS = 600.0
SPARE = 1.25                 # se limpia un cuarto mas de lo que hace falta, para poder elegir...
QUICK, SPARE_QUICK = 2.0, 2.5  # ... y mas del doble si separar un tramo tarda menos de estos segundos (con una tarjeta): lo elegido sale mejor
REGULAR_WORTH = 0.35         # un segundo de frase regular cuenta como un tercio de una buena
LOOK_SOURCES, LOOK_SECONDS = 8, 120.0  # con esto se mira por primera vez cuanta gente habla
NEW_VOICE_SHARE = 0.25       # una voz que aparece despues y pesa esto se pregunta aunque ya haya bastante
EVENT_GAP = 0.25             # segundos entre dos avisos de progreso
SAVE_SECONDS = 900.0         # lo mas que se pierde del entrenamiento si se va la luz
PIECE_SECONDS = 3.4          # avance de los trozos del dataset (3,7 s con 0,3 de solape)
SEGMENT_SECONDS = 5.85       # avance de un tramo de HTDemucs

KEEP = ("val_mel", "val_conv", "val_start", "best_epoch", "preview", "preview_real")  # de cada vuelta, lo que se sigue ensenando en la siguiente
CHECKPOINTS = ("latest.pt", "best.pt", "preview.wav", "preview_real.wav")  # lo que deja el entrenador
TRAINED_FILES = ("dataset", "dataset.json"), ("checkpoints", "latest.pt")  # sin esto no se puede volver a guardar la voz

STATES = {"waiting": "En espera", "listening": "Escuchando", "ready": "Escuchado", "cleaning": "Limpiando", "done": "Limpio",
          "enough": "Limpio (con esto basta)", "later": "Entra al mejorar la voz", "changed": "El cambio entra al mejorar la voz", "failed": "No se puede usar"}
UNUSED = "No ha hecho falta"  # "enough" sin haber limpiado nada de el
WITH_MUSIC = "Tiene música debajo y no se ha podido quitar."


def spread(n):
    """0..n-1 en un orden que cubre todo el audio desde el principio (0, mitad, cuartos...)."""
    if n <= 0:
        return []
    bits = max(1, (n - 1).bit_length())
    return sorted(range(n), key=lambda i: int(format(i, "0%db" % bits)[::-1], 2))


def _blend(old, new):
    """Correccion del ritmo: se acerca a lo visto sin dar bandazos por un bloque raro."""
    return min(20.0, max(0.05, 0.6 * old + 0.4 * new))


class AutoVoice:
    def __init__(self, req, tools):
        self.consent = check_consent(req.get("consent"))  # lo primero: antes de tocar un solo archivo
        self.req, self.tools = req, tools
        if not req.get("run_dir"):
            raise UserError("Falta la carpeta del entrenamiento.")
        self.dir = os.path.abspath(req["run_dir"])
        self.work = os.path.join(self.dir, "auto")
        self.path = os.path.join(self.dir, "auto.json")
        q = str(req.get("quality") or "good").strip().lower()
        self.quality = _QUALITY_NAMES.get(q, q)
        if self.quality not in QUALITIES:
            raise UserError("Calidad no válida: «%s». Elige Rápida, Buena o La mejor." % req.get("quality"))
        self.name = str(req.get("name") or self.consent["voice_owner"]).strip()[:80]
        self.sr_name = str(req.get("sample_rate") or "40k")
        self.mode = str(req.get("mode") or "natural")  # del dataset y del entrenador; solo se pasa
        self.stop = None
        self.s = {}
        self.phase = None
        self._phase_t = self._phase_start = None  # ultimo apunte y principio de la fase en marcha
        self._phase_value = self._phase_from = 0.0
        self._partial = 0.0  # segundos de trabajo ya hechos del bloque que se esta limpiando
        self._steps_now = 0
        self._ready = False  # hay una voz terminada que ya cumple lo que se pide
        self._keep = False  # habia un entrenamiento a medias: se acaba con sus frases
        self._late, self._changed = [], False  # audios que llegaron con el ya empezado, y si se ha cambiado que hacer con los que ya estaban
        self._cut = None  # vueltas que le tocaban con la tarjeta, si acaba antes con el procesador
        self._shown, self._last_emit, self._message = 0.0, 0.0, ""

    # ------------------------------------------------------------ ajustes
    def goal(self, quality=None):
        """Segundos de voz limpia que se buscan."""
        if quality is None and self.req.get("minutes"):
            return max(MIN_SECONDS, float(self.req["minutes"]) * 60.0)
        return QUALITIES[quality or self.quality]["minutes"] * 60.0

    def epochs(self, quality=None):
        if quality is None and self.req.get("epochs"):
            return max(1, int(self.req["epochs"]))
        step = (self.s.get("speed") or {}).get("step")
        return int(QUALITIES[quality or self.quality]["epochs"] * min(MORE_EPOCHS, max(1.0, FAST_STEP / step if step else 1.0)))

    def batch(self):
        return int((self.s.get("train") or {}).get("batch") or self.req.get("batch_size") or self.tools.default_batch())

    def sub(self, *parts):
        return os.path.join(self.work, *parts)

    # ------------------------------------------------------------- estado
    def _listed(self):
        """Los audios de la peticion, comprobados y sin repetir."""
        listed = self.req.get("sources")
        if not isinstance(listed, list) or not listed:
            raise UserError("No hay ningún audio. Añade al menos uno.")
        inside = tuple(os.path.normcase(os.path.join(self.dir, d)) + os.sep for d in ("auto", "dataset", "checkpoints", "export"))
        out, paths, ids = [], set(), set()
        for i, r in enumerate(listed):
            r = {"path": r} if isinstance(r, str) else r
            if not isinstance(r, dict) or not r.get("path"):
                raise UserError("El audio número %d no tiene archivo. Quítalo y vuelve a añadirlo." % (i + 1))
            path = os.path.abspath(str(r["path"]))
            low = os.path.normcase(path)
            if low in paths:
                continue
            paths.add(low)
            if low.startswith(inside):
                raise UserError("«%s» está dentro de las carpetas de trabajo del entrenamiento. Muévelo a otro sitio." % os.path.basename(path))
            sid = str(r.get("id") or i + 1)
            while sid in ids:
                sid += "-2"
            ids.add(sid)
            title = str(r.get("title") or os.path.splitext(os.path.basename(path))[0])[:120]
            opts = {k: clean.parse_choice(r.get(k)) for k in ("music", "noise", "echo")}
            if r.get("alone") is True:  # la persona dice que ya es la voz sola: no hay nada que separar
                opts.update(music="no", alone=True)
            out.append({"path": path, "id": sid, "title": title, "opts": opts})
        if self.req.get("output") and os.path.normcase(os.path.abspath(self.req["output"])) in paths:
            raise UserError("La voz no se puede guardar encima de uno de tus audios. Elige otro nombre.")
        return out

    def _merge(self):
        """Junta lo guardado con la peticion nueva: lo que no ha cambiado se aprovecha."""
        old = read_json(self.path) or {}
        if old.get("format") != FORMAT:
            old = {}
        # Un audio que se quita de la lista se aparta, no se olvida: si vuelve, su limpieza sigue valiendo.
        known = {os.path.normcase(s["path"]): s for s in old.get("parked", []) + old.get("sources", [])}
        for s in known.values():
            if s.get("plan"):
                s.setdefault("clean", old.get("clean", 1))
                s.setdefault("with", "htdemucs")
        # «Empezar otra vez» vale hasta que se prepara lo nuevo: entre medias puede haber una pregunta, una pausa o un cierre.
        # Un «no» dicho a tiempo, con lo de antes aun entero, lo deja como estaba.
        said = None if self.req.get("stop_after") == "analyze" else self.req.get("restart")
        again = not old.get("trained") and bool(old.get("restart") if said is None else said)
        if (old.get("speaker") or {}).get("refs"):
            self._place(old["speaker"]["refs"])
        used, errors = {s["n"] for s in known.values()}, {s["n"]: s.get("error") for s in known.values()}
        srcs = []
        for s in self._listed():
            o = known.pop(os.path.normcase(s["path"]), None)
            s["mark"] = self._mark(s["path"], (o or {}).get("mark"))
            if o:
                s["n"] = o["n"]
                if o.get("mark") == s["mark"] and (o.get("opts") == s["opts"] or _same_work(o, s)):
                    s.update({k: v for k, v in o.items() if k not in s and k not in ("state", "error", "alone")})
            else:
                s["n"] = next(k for k in range(1, 100000) if k not in used)
                used.add(s["n"])
            s["state"], s["alone"] = "waiting", _alone(s)
            srcs.append(s)
        consents = old.get("consents") or []
        if not consents or consents[-1] != self.consent:
            consents.append(self.consent)
        fresh = {"spent": {}, "forecast": {}}
        self.s = {"format": FORMAT, "clean": CLEAN_VERSION, "separator": self.tools.separator_name(), "restart": again, "name": self.name, "quality": self.quality, "sample_rate": self.sr_name, "consent": self.consent, "consents": consents,
                  "phase": "measure", "sources": srcs, "parked": list(known.values()), "speed": old.get("speed") or {}, "speaker": old.get("speaker"), "trained": old.get("trained"),
                  "accepted": old.get("accepted") or {}, "selection": old.get("selection"), "dataset": old.get("dataset"), "train": old.get("train"),
                  "export": old.get("export"), "timing": fresh if old.get("finished") else old.get("timing") or fresh, "created_at": old.get("created_at") or now_iso()}
        # Al volver de una pausa el total sigue donde estaba. Si ha cambiado lo que hay que hacer, se calcula de nuevo.
        t, work = self.s["timing"], key_of(self.goal(), self.epochs(), sorted([s["n"], s["opts"]] for s in srcs))
        self._shown = t.get("shown", 0.0) if t.get("work") == work else 0.0
        t["work"] = work
        self._look_half_done(old)
        ans = self.req.get("answer") or {}
        if ans.get("more_audio") == "continue":
            self.s["accepted"]["more_audio"] = True
        said, kind = self.s["accepted"], self.s["separator"]
        if ans.get("stems_model") in ("accept", "skip"):
            said.update(stems_model=ans["stems_model"], stems_with=kind)
        elif said.get("stems_model") == "accept" and said.get("stems_with", "htdemucs") != kind:
            del said["stems_model"]  # dijo que si a bajar el otro: por este, que pesa mucho mas, se le pregunta
        if ans.get("speaker"):
            self._answer_speaker(ans["speaker"])
        self._see_what_is_new(errors)

    def _learn(self):
        """A una voz ya terminada se le mira como canta, en las frases con las que se entreno, y se guarda con ella. No hacen falta los audios
        originales ni entrenar otra vez, y lo demas se queda como estaba."""
        self.s = read_json(self.path) or {}
        if self.s.get("format") != FORMAT or not self.s.get("trained") or not self._has_files():
            raise UserError("Para mirar cómo canta hacen falta los archivos con los que se entrenó, y ya no están. Pulsa «Añadir audio y mejorarla».")
        self.s["consent"] = self.consent
        said = self.s.setdefault("consents", [])
        if said[-1:] != [self.consent]:
            said.append(self.consent)
        self._ready = True
        # Se guarda una voz entera al lado de la de antes, que se queda, y otra vez en el formato de RVC.
        with contextlib.suppress(OSError):
            out = self._output(self.s.get("export") or {})
            for folder, times in ((self.dir, 3.0), (os.path.dirname(out), 1.1)):
                need, free = times * os.path.getsize(out) + 50e6, shutil.disk_usage(folder).free
                if free < need:
                    raise UserError("No hay sitio en el disco: hacen falta %d MB y quedan %d. Libera espacio y vuelve a intentarlo." % (need / 1e6, free / 1e6))

    def _look_half_done(self, old):
        """Un entrenamiento a medias se acaba con las frases con las que empezo. Cambiarlas (un audio mas, otra calidad) obliga a
        tirar horas de trabajo y empezar de cero, y eso solo lo decide la persona («restart»). Lo nuevo entra al mejorar la voz."""
        ds, tr = self.s["dataset"] or {}, self.s["train"] or {}
        if self.s["trained"] or not ds.get("done") or not tr.get("global_step"):
            return
        if ds.get("key") == self._dataset_key():  # lo ultimo que se eligio es lo que se esta entrenando
            by = (self.s["selection"] or {}).get("by") or {}
            ds.setdefault("selection", self.s["selection"])
            ds.setdefault("quality", old.get("quality"))
            ds.setdefault("made", {"audios": {str(s["n"]): _audio(s) for s in old["sources"] if s.get("done") or str(s["n"]) in by},
                                   "how": [self.sr_name, self.mode], "speaker": (old.get("speaker") or {}).get("chosen")})
        there = all(os.path.isfile(os.path.join(self.dir, *f)) for f in (("dataset", "dataset.json"), ("checkpoints", "latest.pt")))
        self._keep = bool(ds.get("made") and there and not self.s["restart"])

    def _see_what_is_new(self, errors):
        """Mira si la voz ya terminada vale para lo que se pide ahora o que hay que volver a escuchar o a limpiar."""
        srcs, trained, again = self.s["sources"], self.s["trained"], self.s["restart"]
        if self._keep:
            return  # ahora solo se entrena: ya se mirara al mejorarla
        able = self.tools.can_separate() or self.req.get("accept_stems_license") or self.s["accepted"].get("stems_model") == "accept"
        deaf = {s["n"] for s in srcs if s.get("blind") and able}  # se escucharon sin poder quitarles la musica, y ahora se puede
        here = {s["n"] for s in srcs if os.path.isfile(s["path"])}  # si el original ya no esta, vale lo que se limpio de el
        deaf |= {s["n"] for s in srcs if able and s["n"] in here and self._could_be_cleaner(s)}  # ... o ahora se les saca la voz mucho mas limpia
        # Lo que se limpio con otra version se rehace cuando se entrena de cero. Sin con que separar, lo que ya se separo vale mas que nada.
        stale = {s["n"] for s in srcs if s.get("plan") and s.get("clean", 1) < STILL_GOOD and s["n"] in here and (able or not any(s["sep"]))}
        if not trained:
            # Con vueltas dadas que se pueden seguir no se toca nada: tirarlas solo lo decide la persona.
            begun = (self.s["train"] or {}).get("global_step") and os.path.isfile(os.path.join(self.dir, "checkpoints", "latest.pt")) and not again
            deaf = set() if begun else deaf | stale
            if any(s.get("done") for s in srcs if s["n"] in deaf):
                self.tools.emit(event="notice", message="Ahora la voz se saca más limpia de tus audios: lo que ya estaba limpio se limpia otra vez.")
                self._shown = 0.0
        # Una voz terminada vale para lo mismo o para menos: ni se repite ni se cambia por una peor. Con una mejora empezada (a algun audio se le
        # debe algo) no esta terminada: si se pausaba nada mas empezar, al seguir se daba por hecha.
        less = bool(trained) and not trained["epochs"] and QUALITIES[self.quality]["minutes"] < QUALITIES[(self.s["dataset"] or {}).get("quality") or self.quality]["minutes"]
        self._ready = bool(trained) and not deaf and not any(s.get("owed") for s in srcs) and self._made_of() == {k: trained[k] for k in ("audios", "how", "speaker")} \
            and self.goal() <= trained["goal"] and (less or self.epochs() <= trained["epochs"]) \
            and (self._exported() or self._has_files())
        if self._ready:
            for s in srcs:
                if not s.get("plan"):  # entonces tampoco se pudo usar
                    s.update(state="failed", error=errors.get(s["n"]) or "No se puede leer.")
            return
        # Con otros audios u otra cantidad de voz se entrena desde cero. Si solo se piden mas vueltas se sigue con lo que hay.
        if trained and (self.goal() > trained["goal"] or self._made_of() != {k: trained[k] for k in ("audios", "how", "speaker")}):
            deaf |= stale
        before = trained or again and (self.s["dataset"] or {}).get("made")  # con que audios se hizo la de antes
        share = max(1, round(sum(len(s.get("done") or ()) for s in srcs) / len(srcs)))
        for s in srcs:
            if s["n"] in deaf or s.get("plan") and not os.path.isfile(self._levels_file(s)):  # o se han borrado los archivos de trabajo
                self._unplan(s)
            if before and not s.get("done") and (s["n"] in deaf or before["audios"].get(str(s["n"])) != _audio(s)):
                s.setdefault("owed", share)  # nuevo o cambiado: le toca su parte aunque ya hubiera voz de sobra

    def _could_be_cleaner(self, s):
        """Se limpio con el separador ligero, o con el bueno antes de repasar lo que deja, algo que ahora sale mucho mejor."""
        old = s.get("with") != "roformer" or s.get("clean", 1) < MENDED
        return self.s["separator"] == "roformer" and old and bool(s.get("plan")) and (any(s["sep"]) or bool(s["plan"].get("echo")))

    def _made_of(self):
        """Lo que decide que frases salen elegidas, aparte de cuantas: que audios, como se tratan y quien habla."""
        return {"audios": {str(s["n"]): _audio(s) for s in self.s["sources"]}, "how": [self.sr_name, self.mode], "speaker": (self.s.get("speaker") or {}).get("chosen")}

    @staticmethod
    def _mark(path, fallback=None):
        """Tamano y fecha: si cambian, el archivo es otro. Si ya no esta, vale lo que se limpio de el."""
        try:
            st = os.stat(path)
            return [st.st_size, st.st_mtime_ns]
        except OSError:
            return fallback

    def _answer_speaker(self, ids):
        sp = self.s.get("speaker") or {}
        names = list(sp.get("refs") or ())
        ids = [str(i) for i in ([ids] if isinstance(ids, str) else ids)]
        if ids == ["again"]:  # se arrepiente de lo que contesto: se vuelve a preguntar con lo mismo
            self.s["speaker"] = {"again": True}
            for s in self.s["sources"]:
                s.pop("mine", None)
            return
        if not names:
            return  # nadie ha preguntado: se mirara de nuevo cuando toque
        if [i.lower() for i in ids] in (["all"], ["todas"], ["todos"]):
            ids = names
        bad = [i for i in ids if i not in names]
        if bad or not ids:
            raise UserError("Esa voz no está en la lista. Elige entre: %s." % ", ".join(names))
        # Si no se quita ninguna de las que se ensenan, las que no cabian en la lista tampoco sobran.
        if set(ids) >= set(sp.get("shown") or names):
            ids = ids + [n for n in names if n not in ids]
        else:  # si se ha quitado alguna, cada una de esas va con la que mas se le parece
            ids = ids + [n for n, k in (sp.get("near") or {}).items() if k in ids and n not in ids]
        sp.update(chosen=ids, asked=True)

    def save(self):
        if self.phase:
            now, sp = time.monotonic(), self.s["timing"]["spent"]
            sp[self.phase] = round(sp.get(self.phase, 0.0) + now - self._phase_t, 3)
            self._phase_t = now
        self.s["timing"]["shown"], self.s["updated_at"] = round(self._shown, 4), now_iso()
        try:
            write_json(self.path, self.s, indent=1)
        except PermissionError as e:  # lo tiene cogido otro programa: se apunta la proxima vez, que es enseguida
            self.tools.log("no se ha podido guardar el estado: %s" % e)

    def spent(self):
        return sum(self.s["timing"]["spent"].values()) + (time.monotonic() - self._phase_t if self.phase else 0.0)

    def _alive(self):
        """Audios que se pueden seguir trabajando. De uno que falla a medias se aprovecha lo que ya estaba limpio."""
        return [s for s in self.s["sources"] if s["state"] != "failed"]

    def _clean_seconds(self, s):
        """(segundos escuchados, buenos, regulares) de lo que ya esta limpio de un audio."""
        d = list((s.get("done") or {}).values())
        return tuple(sum(x[i] for x in d) for i in range(3))

    # ----------------------------------------------------------- progreso
    @contextlib.contextmanager
    def _in(self, phase):
        self.phase, self._phase_t = phase, time.monotonic()
        self._phase_start, self._phase_value, self._phase_from, self._partial = self._phase_t, 0.0, 0.0, 0.0
        self.s["phase"] = phase
        fc = self.s["timing"]["forecast"]
        if phase != "measure" and phase not in fc and self.s["speed"].get("ready"):
            fc[phase] = round(self.forecast().get(phase, 0.0), 1)
        try:
            yield
        finally:
            self.save()
            self.phase = None

    def tell(self, value, message=None, force=False, **extra):
        """El unico evento de progreso. Como mucho cuatro por segundo, para no ahogar a la app."""
        self._phase_value = max(0.0, min(1.0, value))
        if message is not None:
            self._message = message
        now = time.monotonic()
        if not force and now - self._last_emit < EVENT_GAP:
            return
        self._last_emit = now
        i = PHASE_NAMES.index(self.s["phase"])
        ev = {"event": "auto", "phase": PHASES[i][0], "phase_label": PHASES[i][1], "phase_index": i + 1, "phases": len(PHASES),
              "phase_value": round(self._phase_value, 4)}
        left = self.remaining()
        if left is None:
            ev.update(value=round(self._shown, 4), eta_seconds=None, eta_text="Calculando cuánto va a tardar.", eta_is_max=False)
        else:
            done = self.spent()
            self._shown = max(self._shown, min(0.999, done / max(1e-6, done + left)))
            most = i <= PHASE_NAMES.index("train")  # el entrenador puede parar antes
            ev.update(value=round(self._shown, 4), eta_seconds=int(round(left)), eta_text=eta_text(left, most), eta_is_max=most)
        ev.update(message=self._message, good_seconds=round(self.good_seconds(), 1), goal_seconds=round(self.goal(), 1),
                  sources=[self._source_view(s) for s in self.s["sources"]])
        ev.update(extra)
        self.tools.emit(**ev)

    def _source_view(self, s):
        n, done = len(s.get("blocks") or ()), len(s.get("done") or ())
        _, good, regular = self._clean_seconds(s)
        text = UNUSED if s["state"] == "enough" and not done else STATES[s["state"]]
        warn = self._mixed_text(s)
        notes = (["Está marcado como voz sola, pero se oye música debajo."] if warn else []) + (s.get("notes") or []) + [t for t in (self._unused(s),) if t]
        return {"id": s["id"], "title": s["title"], "state": s["state"], "state_text": text, "seconds": round(s.get("seconds") or 0.0, 1),
                "value": 1.0 if s["state"] in ("done", "enough", "failed") else round(done / n, 3) if n else 0.0,
                "good_seconds": round(good, 1), "regular_seconds": round(regular, 1), "warn": warn, "note": s.get("error") or " ".join(notes)}

    @staticmethod
    def _mixed_text(s):
        """Lo que se hace con uno marcado como voz sola en el que suena musica."""
        if not s.get("mixed") or not s.get("plan"):
            return ""
        if not s["plan"].get("music_left"):
            return "Suena música debajo: se le quita"
        whole = sum(b - a for a, b in s["report"].get("music_at") or ()) > s.get("seconds", 0.0) - 3.0
        return "Suena música debajo: no se puede usar" if whole else "Suena música debajo: solo se usa lo que no la lleva"

    def _unused(self, s):
        """Por que no se ha elegido ninguna frase de un audio que si se ha limpiado. Vacio si se ha usado o no se sabe aun."""
        sel = self.s.get("selection") or {}
        if not s.get("done") or not sel.get("done") or sel.get("from") != self._choice() or str(s["n"]) in sel["by"]:
            return ""
        _, good, regular = self._clean_seconds(s)
        if good + regular < 1.0:
            return "No se ha usado: no tiene ninguna frase que sirva."
        return "No se ha usado: habla otra persona." if s.get("mine", 1.0) < 0.1 else "No se ha usado: los otros audios se oyen más limpios."

    def good_seconds(self):
        """Voz que hay para entrenar: la elegida si ya se ha elegido. Si las frases impecables no llegan a diez minutos se completa
        con las regulares, igual que hara choose(): en las canciones casi todas lo son, y la cuenta se quedaba a cero."""
        sel = self.s.get("selection") or {}
        if sel.get("done") and self.s["phase"] in ("dataset", "train", "export"):
            return sel["seconds"]
        good, regular = (sum(self._clean_seconds(s)[i] for s in self.s["sources"]) for i in (1, 2))
        return max(good, min(self.goal(), RECOMMENDED_SECONDS, good + regular))

    def _songs(self):
        """True si casi todo son canciones. Ahi las frases de una misma persona no se parecen entre si (estrofa grave, estribillo
        agudo, otra mezcla en cada tema): se juntan en varios grupos y no hay forma de saber si son ella o una colaboracion. Lo mismo
        pasa con las voces solas, que suelen ser las de unas canciones, y «mis audios ya son la voz sola» habla de una persona."""
        heard = [s.get("alone") or _sung(s["report"].get("music")) for s in self._alive() if s.get("report")]
        return len(heard) > 0 and sum(heard) * 2 > len(heard)

    def spare(self):
        """Cuanto se limpia de mas para poder elegir. Con el procesador son horas; con una tarjeta, minutos."""
        return SPARE_QUICK if self.s.get("separator") == "roformer" and 0.0 < (self.s.get("speed") or {}).get("segment", 0.0) < QUICK else SPARE

    def _wanted(self):
        """Segundos que cuentan para saber si hay bastante: los de la persona elegida, y los regulares valen menos."""
        t = 0.0
        for s in self.s["sources"]:
            _, good, regular = self._clean_seconds(s)
            t += (good + REGULAR_WORTH * regular) * s.get("mine", 1.0)
        return t

    # ------------------------------------------------------------- tiempo
    def _block_time(self, s, b):
        sp = self.s["speed"]
        d = s["blocks"][b][1] - s["blocks"][b][0] + 2 * clean.CONTEXT
        t = d * sp["dsp"]
        if s["sep"][b]:
            t += math.ceil(d / SEGMENT_SECONDS) * sp["segment"]
        elif s["plan"].get("echo") and self.s["separator"] == "roformer" and self.tools.can_separate():  # solo la segunda red
            t += math.ceil(d / SEGMENT_SECONDS) * 0.5 * sp["segment"]
        if s["plan"].get("echo"):
            t += d * sp["echo"]
        return t * sp.get("clean_scale", 1.0)

    def _listen_time(self, s):
        """Lo que se tarda en escuchar un audio: pasada entera, hasta 3 trozos para la musica y la medida de eco."""
        sp = self.s["speed"]
        t = s.get("seconds", 60.0) * 0.012 + 16.0 * sp["echo"] + 1.0
        if s["opts"]["music"] != "no" and self.tools.can_separate():
            t += 2.0 * sp["segment"]
        return t * sp.get("listen_scale", 1.0)

    def _owes(self):
        """{audio: bloques suyos que hay que limpiar en cualquier caso}: los anadidos a una voz ya terminada."""
        left = {s["n"]: min(s.get("owed", 0), len(s.get("blocks") or ())) - len(s.get("done") or ()) for s in self._alive()}
        return {n: k for n, k in left.items() if k > 0}

    def _clean_forecast(self, goal):
        """(segundos que faltan de limpieza, segundos de voz que habra) para llegar a 'goal'."""
        sp, t, got = self.s["speed"], 0.0, self._wanted()
        heard = sum(self._clean_seconds(s)[0] for s in self.s["sources"])
        rate = min(0.95, max(0.1, (got + 30.0) / (heard + 60.0)))  # voz util por segundo de audio, segun lo visto
        owes = self._owes()
        for s, b in self._order():
            if got >= goal * self.spare() and not any(k > 0 for k in owes.values()):
                break
            t += self._block_time(s, b)
            got += rate * (s["blocks"][b][1] - s["blocks"][b][0])
            owes[s["n"]] = owes.get(s["n"], 0) - 1
        for s in self._alive():
            if not s.get("plan") and (got < goal * self.spare() or s.get("owed")):  # aun no se ha escuchado: se cuenta como si llevara musica
                d = min(s.get("seconds", 60.0), max(60.0 * s.get("owed", 0), (goal * self.spare() - got) / rate))
                one = sp["dsp"] + (sp["segment"] / SEGMENT_SECONDS if s["opts"]["music"] != "no" and self.tools.can_separate() else 0.0)
                t += 1.1 * d * one * sp.get("clean_scale", 1.0)
                got += rate * d
        return max(0.0, t - self._partial), got

    def forecast(self, quality=None):
        """Segundos que faltan en cada fase: lo medido en este ordenador por el trabajo que queda. Con 'quality', lo
        que costaria esa calidad empezando el entrenamiento de cero."""
        sp, sel = self.s["speed"], self.s.get("selection") or {}
        out = {"analyze": sum(self._listen_time(s) for s in self._alive() if not s.get("plan"))}
        picked = quality is None and (self._keep or self.s["phase"] in ("dataset", "train", "export"))
        # Lo ya entrenado solo descuenta si las frases son las mismas: con otros audios u otra calidad se empieza de cero.
        same = quality is None and (picked or sel.get("from") == self._choice()) and (self.s.get("dataset") or {}).get("key") == self._dataset_key()
        if picked:
            use, out["clean"], out["pick"] = sel["seconds"], 0.0, 0.0
        else:
            out["clean"], got = self._clean_forecast(self.goal(quality))
            use = max(30.0, min(self.goal(quality), got))
            out["pick"] = 1.0 + 0.02 * use
        ds = self.s["dataset"] if same else {}
        before = self._analyzed(ds) if self.s["phase"] != "dataset" else 0.0  # en su fase ya lo descuenta _pace
        out["dataset"] = 0.0 if ds.get("done") else sp["feature_load"] + 1.1 * use * (sp["features"] + 0.02) * (1.0 - before)
        n = self._pieces(ds.get("report")) or max(1, int(use / PIECE_SECONDS))
        tr = same and self.s.get("train") or {}
        per_epoch = math.ceil(n / min(self.batch(), n))
        epochs = self.epochs(quality)
        left = 0 if self._trained(tr, epochs) else max(0, per_epoch * epochs - tr.get("global_step", 0))
        load = sp["train_load"] if left and not self._steps_now else 0.0
        out["train"] = load + left * tr.get("sec_per_step", sp["step"]) + left / per_epoch * tr.get("epoch_extra", self._epoch_extra(n))
        out["export"] = 5.0 + 0.012 * use
        return out

    def _choice(self):
        return key_of(self._made_of(), self.goal())

    def _dataset_key(self):
        return key_of((self.s.get("selection") or {}).get("key"), self.sr_name, self.mode)

    @staticmethod
    def _trained(tr, epochs):
        """No queda nada por entrenar: estan todas las vueltas, o paro solo porque la voz ya no mejoraba."""
        return bool(tr.get("done") and (tr.get("epochs") == epochs or tr.get("stopped")))

    @staticmethod
    def _analyzed(ds):
        """Parte del analisis de las frases que ya se habia hecho antes de una pausa."""
        n = len(ds.get("ids") or ()) + len(ds.get("quiet") or ())
        return (ds.get("featured") or 0) / n if n else 0.0

    @staticmethod
    def _pieces(report):
        """Trozos con los que se entrena: los de voz y los de silencio (aprender a callar)."""
        r = report or {}
        return int(r.get("train_pieces") or 0) + int(r.get("silence_pieces") or 0)

    def _epoch_extra(self, n):
        """Segundos de cada vuelta que no son pasos: el entrenador prueba la voz con las frases reservadas."""
        return self.s["speed"]["epoch_extra"] + self.s["speed"].get("epoch_piece", 0.0) * n

    def remaining(self):
        if not self.s["speed"].get("ready"):
            return None
        i, left = PHASE_NAMES.index(self.s["phase"]), 0.0
        for k, v in self.forecast().items():
            j = PHASE_NAMES.index(k)
            if j == i and k in ("analyze", "pick", "dataset", "export"):
                v = self._pace(v)
            left += v if j >= i else 0.0
        return left

    def _pace(self, guess):
        """Lo que falta de la fase en marcha: lo previsto al principio y, segun avanza, el ritmo que lleva de verdad."""
        if self.phase == "analyze":
            return guess  # se corrige audio a audio (listen_scale)
        v = self._phase_value
        done = v - self._phase_from
        w = min(1.0, 3.0 * done)
        real = (time.monotonic() - self._phase_start) / done if done > 0.03 and self.phase else guess
        return (1.0 - v) * (w * real + (1.0 - w) * guess)

    # -------------------------------------------------------------- fases
    def run(self):
        os.makedirs(self.work, exist_ok=True)
        with only_one(self.sub("en_uso.lock")):
            learn = self.req.get("only") == "manner"
            self._learn() if learn else self._merge()
            self.stop = Stop(self.req.get("pause_file"), self.req.get("cancel_file"), self._cancelled)
            self._sweep()
            try:
                if not learn:
                    self._recover_all()
                self.save()
                return self._go()
            except Paused:
                self.save()
                return {"status": "paused", "phase": self.s["phase"], "message": "En pausa. Cuando quieras, sigue donde estaba."}
            except Need as n:
                self.save()
                self.tools.emit(event="need", **n.data)
                return {"status": "need", "what": n.data["what"], "phase": self.s["phase"], "message": n.data["message"]}
            except Exception as e:
                if self.s.get("restart") and self.s["phase"] in ("measure", "analyze"):
                    self.s["restart"] = False  # no ha podido ni empezar (internet, disco, un audio que falta): lo que estaba a medias sigue ahi
                    self.save()
                if no_memory(e):
                    if "cuda" in str(e).lower() or "GPU" in str(e):
                        raise UserError("A la tarjeta gráfica le falta memoria. Cierra lo que la esté usando (un juego, el navegador) y dale a seguir: "
                                        "lo hecho no se pierde. Si se repite, elige «CPU» en Voice Lab, pestaña Motor.") from e
                    raise UserError("El ordenador se ha quedado sin memoria. Cierra otros programas y dale a seguir: lo hecho no se pierde.") from e
                if card_failed(e):
                    raise UserError(DEAD_CARD) from e
                raise
            finally:
                self.stop.close()

    def _sweep(self):
        """Carpetas de trabajo y restos a medias de un cierre brusco (uno del entrenador puede ocupar mas de 1 GB)."""
        for d in ("limpias", "frases", "niveles", "elegidas", "muestras"):
            os.makedirs(self.sub(d), exist_ok=True)
        for d in (self.sub("limpias"), self.sub("frases"), self.sub("niveles"), self.dir, os.path.join(self.dir, "checkpoints"), os.path.join(self.dir, "export")):
            for f in os.listdir(d) if os.path.isdir(d) else ():
                if f.endswith(".tmp"):
                    with contextlib.suppress(OSError):
                        os.remove(os.path.join(d, f))

    def _cancelled(self):
        """Lo llama el hilo que vigila. Lo que hay en el disco es valido en cualquier instante, asi que basta con salir."""
        self.tools.quit({"event": "result", "status": "cancelled", "phase": self.s.get("phase"), "message": "Cancelado. Lo que ya estaba hecho se guarda."})

    def _go(self):
        if self._ready and self.req.get("stop_after") != "analyze":
            for s in self._alive():
                s["state"] = "enough" if s["state"] == "ready" else s["state"]
            with self._in("export"):
                out = self._export()
            return self._finish(out)
        if self._keep and self.req.get("stop_after") != "analyze":
            return self._carry_on()
        self._probe_files()
        self._check_disk()
        with self._in("measure"):
            self._measure()
        with self._in("analyze"):
            self._analyze()
        if self.req.get("stop_after") == "analyze":
            return self._plan()
        # Con entrevistas o videos se pregunta pronto quien es, para no limpiar horas de otra persona. En canciones saldrian grupos
        # nuevos al seguir y habria que preguntar otra vez: se limpia lo que haga falta y se pregunta al final, una sola vez.
        look, must = not (self.s.get("speaker") or {}).get("looked") and not self._songs(), False
        while True:  # cada vuelta limpia al menos un bloque mas, o ya no quedan y _pick termina
            with self._in("clean"):
                self._clean(look, must)
            with self._in("pick"):
                if self._pick():
                    break
            look, must = False, True
        with self._in("dataset"):
            self._dataset()
        with self._in("train"):
            self._train()
        with self._in("export"):
            out = self._export()
        return self._finish(out)

    def _carry_on(self):
        """Sigue un entrenamiento a medias donde estaba, sin volver a mirar los audios."""
        ds = self.s["dataset"]
        self.s["selection"] = ds["selection"]
        for s in self.s["sources"]:
            was = ds["made"]["audios"].get(str(s["n"]))
            s["state"] = "done" if s.get("done") else "enough"
            if was is None:
                s["state"] = "later"
                self._late.append(s["title"])
            elif was != _audio(s):  # el mismo audio, tratado de otra manera
                s["state"], self._changed = "changed", True
        if self._late or self._changed:
            what = "«%s»" % self._late[0] if len(self._late) == 1 else "Los %d audios nuevos" % len(self._late)
            if self._changed:
                what = what + " y lo que has cambiado en los demás entran" if self._late else "Lo que has cambiado en los audios entra"
            else:
                what += " entra" if len(self._late) == 1 else " entran"
            self.tools.emit(event="notice", message="Sigo con la voz que estaba a medias, donde iba. %s después: cuando acabe, pulsa «Añadir audio y mejorarla»." % what)
        self._check_disk()
        with self._in("measure"):
            self._measure(clean_too=False)
        with self._in("train"):
            self._train()
        with self._in("export"):
            out = self._export()
        return self._finish(out)

    # ------------------------------------------------------- antes de empezar
    def _fail(self, s, e):
        """Aparta un audio que no se puede usar y sigue con los demas. Si la culpa no es del audio, lo para todo."""
        if no_memory(e):
            raise e
        if card_failed(e):
            raise UserError(DEAD_CARD) from e
        if isinstance(e, OSError) and e.errno in (errno.ENOSPC, errno.EDQUOT if hasattr(errno, "EDQUOT") else -1):
            raise UserError("Se ha llenado el disco. Libera espacio y dale a seguir: lo hecho no se pierde.") from e
        self.tools.log("%s: %r" % (s["title"], e))
        t = cannot_read(e)
        if s.get("done"):
            t += " Se usa lo que ya estaba limpio."
        s["state"], s["error"] = "failed", t

    def _need_one(self):
        if not self._alive() and not any(s.get("done") for s in self.s["sources"]):
            raise UserError("No se puede usar ningún audio. " + " ".join("«%s»: %s" % (s["title"], s["error"]) for s in self.s["sources"][:3]))

    def _probe_files(self):
        """Duracion de cada audio."""
        for s in self.s["sources"]:
            if s.get("plan"):
                continue
            try:
                s["seconds"] = round(wav_info(s["path"])["seconds"], 2)
                if s["seconds"] < 3.0:
                    raise UserError("Dura menos de 3 segundos. Añade uno más largo.")
            except (OSError, ValueError) as e:
                self._fail(s, e)
        self._need_one()

    def _check_disk(self):
        """Sitio para lo mas gordo a la vez: audio limpio, dataset y dos copias del punto de control."""
        goal, sel, ds = self.goal(), self.s.get("selection") or {}, self.s.get("dataset") or {}
        total = min(2.0 * goal, sum(s.get("seconds", 0.0) for s in self._alive()))
        stems = not self._keep and self.s["accepted"].get("stems_model") != "skip" and any(s["opts"]["music"] != "no" or _may_separate(s) for s in self._alive())
        need = 0.35e9 + self.tools.checkpoint_bytes(self.dir) + self.tools.download_bytes(stems)
        same = self._keep or sel.get("done") and sel.get("from") == self._choice()
        had = sel.get("seconds", 0.0) if sel.get("done") else 0.0  # se borra antes de hacer lo nuevo: su sitio se aprovecha
        if not same:
            need += max(0.0, total - sum(self._clean_seconds(s)[0] for s in self._alive())) * 150e3 + max(0.0, min(goal, total) - had) * 150e3
        if not same or not ds.get("done"):
            need += max(0.0, min(goal, total) - (had if ds.get("done") else 0.0)) * 400e3
        free = shutil.disk_usage(self.dir).free
        self.s["disk"] = {"need_mb": int(need / 1e6), "free_mb": int(free / 1e6)}
        if free < need:
            raise UserError("No hay sitio en el disco: hacen falta %s GB y quedan %s GB. Libera espacio y vuelve a intentarlo."
                            % tuple(("%.1f" % (v / 1e9)).replace(".", ",") for v in (need, free)))

    def _measure(self, clean_too=True):
        """Baja lo que falte y cronometra este ordenador: separar un tramo, analizar 4 s y dos pasos de entrenamiento."""
        self.tell(0.0, "Comprobando que está todo.", force=True)
        self.tools.check_ready()
        srcs = self._alive()
        wants = clean_too and any(_may_separate(s) for s in srcs)
        if wants and not self.tools.stems_ready():
            ok = "accept" if self.req.get("accept_stems_license") else self.s["accepted"].get("stems_model")
            if ok is None:
                raise Need({"what": "stems_model", "message": self.tools.stems_notice(), "options": ["accept", "skip"], "download_mb": self.tools.stems_mb()})
            if ok == "accept":
                self.tools.allow_stems()
        have = self.tools.can_separate()
        if clean_too and have and self.s["separator"] == "roformer":  # el bueno quita tambien la reverb de una voz sin musica
            wants = wants or any((s.get("plan") or {}).get("echo") for s in srcs)
        self.tools.fetch(lambda msg, v: (self.stop.check(), self.tell(0.3 * v, msg)), wants and have)
        mark = [self.tools.signature(), self.batch(), self.sr_name, self.mode, self.s["separator"] if wants and have else False]
        sp = self.s["speed"]
        if sp.get("ready") and sp["mark"][:-1] == mark[:-1]:
            if mark[-1] and sp["mark"][-1] != mark[-1]:  # lo demas ya se sabe: a una voz hecha con voces solas se le anaden canciones
                self._time_separator(0.4)
            return
        self.s["speed"] = sp = {"mark": mark, "segment": 0.0}
        for k in ("sec_per_step", "epoch_extra"):  # lo que tardaba con otro motor ya no vale: decide cada cuanto se guarda
            (self.s.get("train") or {}).pop(k, None)
        self.tell(0.3, "Cronometrando la limpieza.", force=True)
        sp["dsp"], sp["echo"] = time_cleaning()
        self.stop.check()
        if wants and have:
            self._time_separator(0.4)
        self.tell(0.6, "Cronometrando el análisis de la voz.", force=True)
        sp["feature_load"], sp["features"] = self.tools.time_features()
        self.stop.check()
        self.tell(0.75, "Cronometrando dos pasos de entrenamiento.", force=True)
        sp.update(self.tools.time_training(self.batch(), self.sr_name))  # step, train_load, epoch_extra, epoch_piece
        sp["mark"] = [self.tools.signature()] + mark[1:]  # si no ha cabido en la tarjeta, ahora va con el procesador
        self.stop.check()
        for k, v in sp.items():
            if isinstance(v, float):
                sp[k] = round(v, 5)
        sp["ready"] = True
        self.s["timing"]["at_start"] = round(self.spent() + sum(self.forecast().values()), 1)
        self.tell(1.0, "Listo para empezar.", force=True)

    def _time_separator(self, v):
        self.tell(v, "Cronometrando cómo separa la voz de la música.", force=True)
        self.s["speed"]["segment"] = round(self.tools.time_separation(), 5)
        self.s["speed"]["mark"][-1] = self.s["separator"]
        self.stop.check()

    # -------------------------------------------------------------- escuchar
    @staticmethod
    def _unplan(s):
        for k in ("plan", "report", "notes", "blocks", "sep", "key", "sounds", "done", "mine", "blind", "clean", "with", "as"):
            s.pop(k, None)

    def _levels_file(self, s):
        return self.sub("niveles", "%03d.npz" % s["n"])

    def _levels(self, s, env=None, clip=None):
        """Nivel cada 50 ms y tramos saturados del archivo entero (hacen falta en cada bloque)."""
        path = self._levels_file(s)
        if env is not None:
            with open(path + ".tmp", "wb") as f:
                np.savez(f, env=env.astype(np.float32), clip=clip)
            replace(path + ".tmp", path)
            return None
        with np.load(path, allow_pickle=False) as z:
            return z["env"].astype(np.float64), z["clip"]

    def _analyze(self):
        todo = [s for s in self._alive() if not s.get("plan")]
        for i, s in enumerate(todo):
            self.stop.check()
            s["state"] = "listening"
            guess, t0 = self._listen_time(s), time.monotonic()

            def step(v, i=i, s=s):
                self.stop.check()
                self.tell((i + v) / len(todo), "Escuchando «%s»." % s["title"])

            try:
                step(0.0)
                self._listen(s, step)
                sp = self.s["speed"]
                old = sp.get("listen_scale", 1.0)
                sp["listen_scale"] = round(_blend(old, old * (time.monotonic() - t0) / max(guess, 0.1)), 3)
            except (Paused, clean.Cancelled):
                s["state"] = "waiting"
                raise Paused() from None
            except EngineError:
                raise
            except Exception as e:  # noqa: BLE001 - un audio malo no para a los demas
                self._fail(s, e)
            self.save()
            self.tell((i + 1) / len(todo), force=True)
        self._need_one()
        if todo:
            # Con voces solas no se contaba con separar nada, y al escucharlas puede salir que si: llevan mucha reverb, o musica debajo.
            heavy = any(any(s.get("sep") or ()) or self.s["separator"] == "roformer" and (s.get("plan") or {}).get("echo") for s in self._alive())
            if heavy and self.tools.can_separate() and not self.s["speed"]["mark"][-1]:
                self._time_separator(1.0)
            self.s["timing"]["after_listening"] = round(self.spent() + sum(self.forecast().values()), 1)
            mixed = [s for s in todo if s.get("mixed")]
            if mixed:  # se dice ya, y no solo en su fila: la persona creia que no habia nada que quitar
                one = len(mixed) == 1
                who = "En «%s», que está marcado como voz sola," % mixed[0]["title"] if one else "En %d audios marcados como voz sola" % len(mixed)
                what = "se le%s quita, como a una canción" % ("" if one else "s")
                if not self.tools.can_separate():
                    what = "solo se usan los trozos que no la llevan. Para aprovechar%s, elige «Quitar la música» en %s" % (
                        ("lo entero", "ese audio") if one else ("los enteros", "esos audios"))
                self.tools.emit(event="notice", message="%s suena música debajo: %s." % (who, what))

    def _listen(self, s, step):
        o, can = s["opts"], self.tools.can_separate()
        said = bool(o.get("alone"))
        src = clean.Source(s["path"])
        try:
            rep = clean.analyze(src, self.tools.separator() if o["music"] != "no" or said else None, o["music"], step, alone=said)
        finally:
            src.close()
        if rep.get("problem"):
            raise UserError(rep["problem"])
        env, clip = rep.pop("env"), rep.pop("clip")
        # Dice que es la voz sola y se oye musica debajo: con ella dentro la voz saldria con musica, asi que se trata como una cancion.
        s["mixed"] = said and bool(rep["music"] or rep.get("music_left"))
        s["alone"] = _alone(s)
        self._levels(s, env, clip)
        self._beats(s, rep)
        music = "auto" if s["mixed"] else o["music"]
        plan, notes = clean.make_plan(rep, music, o["noise"], o["echo"], can, self._noise_limit())
        s.update(report=rep, plan=plan, notes=notes, done={}, state="ready", blind=music != "no" and not can)
        s["blocks"] = [[round(a, 3), round(b, 3)] for a, b in clean.plan_blocks(env, src.seconds)]
        s["sep"] = [clean.needs_separation(block_env(env, a, b), rep["level_db"], plan) for a, b in s["blocks"]]
        # Lo limpiado con el separador bueno es otra cosa: sin esto se aprovecharia lo del ligero, y las frases parecerian las mismas.
        best = ["roformer"] if can and self.s["separator"] == "roformer" and (any(s["sep"]) or plan.get("echo")) else []
        s["key"] = s["sounds"] = key_of(CLEAN_VERSION, s["mark"], plan, s["blocks"], s["sep"], rep["use_channels"], rep["level_db"], *best)
        if s["alone"]:  # suena igual, pero la nota de cada frase es otra. Si se eligen las mismas no se entrena otra vez
            s["key"] = _as_voice(s["sounds"])
        s["clean"], s["with"] = CLEAN_VERSION, self.s["separator"] if can else "htdemucs"
        self._recover(s)

    def _beats(self, s, rep, again=False):
        """Lo que hace falta para contar la musica, si es una cancion: sus golpes cada 10 ms (con ellos se sabe si canta por delante o por detras del pulso)
        y, aparte, donde empieza cada compas (con eso, el ritmo de sus frases). again: ya habia algo y se quiere mas; si falla, sigue valiendo."""
        paths = [self.sub("niveles", name % s["n"]) for name in manner.HEARD]
        try:
            for path in () if again else paths:
                with contextlib.suppress(FileNotFoundError):
                    os.remove(path)
            if not rep.get("music"):
                return
            src, ear = clean.Source(s["path"]), bars.Ear()
            try:
                for a in range(0, int(src.seconds), 30):
                    self.stop.check()
                    ear.feed(pick.to16k(src.read(src.grid(a), 30 * src.sr).mean(axis=0), src.sr))
            finally:
                src.close()
            heard = ear.done()
            for path, write in zip(paths, (lambda f: np.save(f, heard["env"]), lambda f: np.savez(f, **heard))):
                with open(path + ".tmp", "wb") as f:
                    write(f)
                replace(path + ".tmp", path)
        except Paused:
            raise
        except Exception as e:  # noqa: BLE001 (es un extra: sin el pulso se entrena igual, y antes esto paraba el entrenamiento o dejaba fuera la cancion)
            self.tools.log("pulso de %s: %r" % (s["title"], e))

    def _hear_again(self):
        """Las voces entrenadas antes de la 1.18 no llevan apuntado donde empieza cada compas. Si sus canciones siguen en el disco se vuelven a escuchar; si no,
        el ritmo sale de los golpes que hubiera o de la voz sola."""
        by = (self.s.get("selection") or {}).get("by") or {}
        for s in self.s["sources"]:
            if str(s["n"]) in by and (s.get("report") or {}).get("music") and not os.path.isfile(self.sub("niveles", manner.HEARD[1] % s["n"])) \
                    and os.path.isfile(s["path"]) and self._mark(s["path"]) == s.get("mark"):
                self.tell(0.0, "Escuchando el ritmo de «%s»." % s["title"], force=True)
                self._beats(s, s["report"], again=True)

    def _noise_limit(self):
        """Separar la voz quita el ruido mejor que el reductor, pero cuesta mucho mas. Con una GPU sale a cuenta
        casi siempre; con la CPU, solo si el ruido es fuerte."""
        return 30.0 if 0.0 < self.s["speed"].get("segment", 0.0) < 1.0 else clean.SEPARATE_NOISE_SNR

    def _plan(self):
        """Respuesta a stop_after = analyze: lo que se ha oido y cuanto tardaria cada calidad."""
        opts = []
        for q, d in QUALITIES.items():
            sec = sum(self.forecast(q).values())
            opts.append({"id": q, "label": d["label"], "minutes": d["minutes"], "epochs": self.epochs(q), "eta_seconds": int(sec), "eta_text": "Tarda como mucho %s." % human_time(sec)})
        srcs = []
        for s in self.s["sources"]:
            rep = {k: v for k, v in (s.get("report") or {}).items() if k != "probes"}
            srcs.append(dict(self._source_view(s), report=rep, plan=s.get("plan"), notes=s.get("notes") or []))
        return {"status": "plan", "heard_seconds": round(sum(s.get("seconds", 0.0) for s in self._alive()), 1), "qualities": opts, "sources": srcs,
                "message": "Audios escuchados. Elige la calidad y empieza."}

    # -------------------------------------------------------------- limpiar
    def _order(self):
        """Bloques pendientes: uno de cada audio por turno, y dentro de cada audio repartidos por todo el. Los audios
        en los que no se ha oido a la persona elegida van al final."""
        groups = [], []
        for s in self._alive():
            if s.get("plan"):
                groups[s.get("mine", 1.0) < 0.1].append((s, spread(len(s["blocks"]))))
        # El turno de cada bloque no depende de los que ya estan hechos: asi, cortando y siguiendo salen los mismos.
        return [(s, bs[i]) for g in groups for i in range(max((len(bs) for _, bs in g), default=0)) for s, bs in g
                if i < len(bs) and str(bs[i]) not in s["done"]]

    def _files(self, s, b):
        n = "%03d_b%04d" % (s["n"], b)
        return self.sub("limpias", n + ".wav"), self.sub("frases", n + ".json")

    def _recover(self, s):
        """Bloques ya limpios de una vez anterior que siguen valiendo: sus archivos existen y su clave es la de ahora."""
        for b in range(len(s["blocks"])):
            wav, js = self._files(s, b)
            d = read_json(js)
            if d and s.get("with") == "roformer" != (d.get("info") or {}).get("with", "roformer"):
                continue  # la clave es la misma, pero este lo limpio el ligero
            if d and s.get("sounds") and d.get("key") == (s["sounds"] if s["alone"] else _as_voice(s["sounds"])) and self._judge_again(s, d):
                write_json(js, d)
            if d and d.get("key") == s["key"] and (os.path.isfile(wav) or all(p["label"] == pick.OUT for p in d["phrases"])):
                s["done"][str(b)] = [d["seconds"], d["good_seconds"], d["regular_seconds"]]

    @staticmethod
    def _judge_again(s, d):
        """Un bloque ya limpio de un audio en el que se marca (o se deja de marcar) que es la voz sola: suena igual y solo cambian las notas, que se
        ponen aqui. False si asi entra una frase que se descarto: de esas no se guarda el audio, y ese bloque se limpia otra vez."""
        for p in d["phrases"]:
            p["song"] = s["alone"]
            p["score"], p["label"], p["why"] = pick.judge(p)
            if p["label"] != pick.OUT and "at" not in p:
                return False
        d.update(_useful(d["phrases"]), key=s["key"])
        return True

    def _recover_all(self):
        for s in self.s["sources"]:
            if s.get("plan"):
                s["done"] = {}
                self._recover(s)
                s["state"] = "done" if len(s["done"]) == len(s["blocks"]) else "ready"

    def _clean_enough(self, look):
        if self._owes():
            return False
        got = self._wanted()
        if got >= self.goal() * self.spare():
            return True
        seen = sum(1 for s in self._alive() if s.get("done"))
        return look and got >= LOOK_SECONDS and seen >= min(LOOK_SOURCES, len(self._alive()))

    def _clean(self, look, must):
        """Limpia bloques hasta tener bastante. look: basta con lo necesario para saber quien habla; must: uno al menos."""
        order, owes = self._order(), self._owes()
        total = max(1.0, sum(self._block_time(s, b) for s, b in order))
        passed = due = 0.0
        for s, b in order:
            if owes.get(s["n"], 0) > 0:
                due += self._block_time(s, b)
                owes[s["n"]] -= 1

        def part(t):
            """Cuanto va de la fase: la voz que hay frente a la que se busca o, antes, lo que se debe a los audios nuevos."""
            v = max(self._wanted() / (self.goal() * self.spare()), t / total)
            return min(v, t / due) if due else v

        for s, b in order:
            if self._clean_enough(look) and not must:
                break
            if s["state"] == "failed":
                continue  # fallo en un bloque anterior de esta misma vuelta
            self.stop.check()
            s["state"], must = "cleaning", False
            guess, t0 = self._block_time(s, b), time.monotonic()
            what = "%s «%s», minuto %s." % ("Quitando la música de" if s["sep"][b] else "Limpiando", s["title"], clock(s["blocks"][b][0]))

            def step(v, guess=guess, what=what, passed=passed):
                self.stop.check()
                self._partial = v * guess
                self.tell(part(passed + v * guess), what)

            try:
                step(0.0)
                self._clean_block(s, b, step)
                sp = self.s["speed"]
                old = sp.get("clean_scale", 1.0)
                sp["clean_scale"] = round(_blend(old, old * (time.monotonic() - t0) / max(guess, 1e-3)), 4)
            except (Paused, clean.Cancelled):
                s["state"] = "ready"
                raise Paused() from None
            except EngineError:
                raise
            except Exception as e:  # noqa: BLE001
                self._fail(s, e)
                self._need_one()
            self._partial = 0.0
            passed += guess
            if s["state"] == "cleaning":
                s["state"] = "done" if len(s["done"]) == len(s["blocks"]) else "ready"
            self.save()
            self.tell(part(passed), force=True)

    def _clean_block(self, s, b, step):
        a, e = s["blocks"][b]
        env, clip = self._levels(s)
        out, y, sr, info = [], None, None, {}
        # Un bloque entero mas de 35 dB por debajo de la voz es silencio o fondo: no hay nada que limpiar.
        if clean.db(np.percentile(block_env(env, a, e), 98)) > s["report"]["level_db"] - 35.0:
            src = clean.Source(s["path"])
            src.channels = s["report"]["use_channels"]
            try:
                x, lead, count = clean.read_block(src, a, e)
            finally:
                src.close()
            sr = src.sr
            music_at = self._music_left(s, x, sr, a, e)
            if sum(min(e, j) - max(a, i) for i, j in music_at) > e - a - 3.0:
                return self._keep_block(s, b, sr, None, [{"start": a, "end": e, "seconds": round(e - a, 2), "score": 0, "label": pick.OUT,
                                                          "why": WITH_MUSIC, "f0": 0.0, "level_db": -120.0}], info)
            sep = self.tools.separator(lambda v: step(0.9 * v)) if s["sep"][b] or s["plan"].get("echo") else None
            y, info, music = clean.clean_block(x, sr, s["plan"], lead, count, sep, s["sep"][b], self.stop.paused)
            self.stop.check()
            snr = info["snr_before"] if info["snr_before"] is not None or info.get("dry") else s["report"].get("snr_db")
            # Si la red la ha dejado seca, el eco que se midio al escuchar ya no esta: restarle nota tiraba voz buena.
            echo = info["echo_db"] if info["echo_db"] is not None else None if info.get("dry") else s["report"].get("echo_db")
            if info.get("separated") or info.get("dry"):
                info["with"] = self.s["separator"]
                if info["with"] != s.get("with"):
                    s["with"] = "htdemucs"  # una parte con cada uno: cuando se pueda, se rehace con el bueno
            # Una voz sola suele ser la de una cancion, con su reverb y sus dobles: con las cuentas de una entrevista se tiraba mas de la mitad.
            out = pick.phrases_of_block(y, sr, a, snr, music, clip, echo, noisy=not s["report"].get("music"), song=s.get("alone") or None)
            pick.mark_hurt(out, info.pop("hurt", None), a)
            for p in out:
                if any(p["start"] < j and p["end"] > i for i, j in music_at):
                    p.update(score=0, label=pick.OUT, why=WITH_MUSIC)
        self._keep_block(s, b, sr or 48000, y, out, info)

    @staticmethod
    def _music_left(s, x, sr, a, e):
        """[(inicio, fin)] de un bloque en los que suena musica que no se puede quitar: con ella dentro no se entrena."""
        if not s["plan"].get("music_left"):
            return []
        at = s["report"].get("music_at")
        if at is None:  # se escucho con una version anterior, que no lo apuntaba
            return [(a, e)] if clean.under(x.mean(axis=0), sr) > 0 else []
        return [(i, j) for i, j in at if i < e and j > a]

    def _keep_block(self, s, b, sr, y, out, info):
        """Guarda las frases de un bloque. Si otro programa tiene cogidos los archivos de trabajo se insiste, y si no hay forma se para: la culpa
        no es de la cancion, y antes se daba por mala y se entrenaba sin ella."""
        for wait in (3.0, 8.0, None):
            try:
                return self._write_block(s, b, sr, y, [dict(p) for p in out], info)
            except PermissionError as e:
                if wait is None:
                    raise EngineError("%s Lo hecho no se pierde." % e) from e
                self.stop.check()
                time.sleep(wait)

    def _write_block(self, s, b, sr, y, out, info):
        """Su audio, en un WAV (sin el de las descartadas), y sus medidas, en un JSON."""
        a, e = s["blocks"][b]
        wav, js = self._files(s, b)
        with WavWriter(wav + ".tmp", sr) as w:
            for i, p in enumerate(out):
                p.update(src=s["n"], block=b, i=i)
                if p["label"] == pick.OUT:  # no se guarda su audio, solo el motivo
                    p.pop("stats", None)
                    p.pop("hist", None)
                    continue
                p["at"], x = w.frames, y[round((p["start"] - a) * sr) : round((p["end"] - a) * sr)]
                top = float(np.abs(x).max()) if len(x) else 0.0
                if top > 0.99:  # un video muy fuerte pasa de 1,0 y al guardarlo se cortaria: se baja y se apunta cuanto
                    p["gain"] = 0.99 / top
                    x = x * p["gain"]
                w.write(x)
                p["len"] = w.frames - p["at"]
            frames = w.frames
        if frames:
            replace(wav + ".tmp", wav)
        else:
            os.remove(wav + ".tmp")
        d = {"key": s["key"], "seconds": round(e - a, 2), "sr": sr, "info": info, "phrases": out, **_useful(out)}
        write_json(js, d)  # lo ultimo: si este archivo existe, el bloque esta entero
        s["done"][str(b)] = [d["seconds"], d["good_seconds"], d["regular_seconds"]]

    # --------------------------------------------------------------- elegir
    def _phrases(self):
        out = []
        for s in sorted(self.s["sources"], key=lambda s: s["n"]):  # siempre igual, aunque la app cambie el orden de la lista
            for b in sorted(int(k) for k in (s.get("done") or ())):
                d = read_json(self._files(s, b)[1])
                for p in d["phrases"] if d else ():
                    p["sr"], p["ref"] = d["sr"], "%d:%d:%d" % (p["src"], p["block"], p["i"])
                    out.append(p)
        return out

    def _pick(self):
        """True si ya hay seleccion. False si conviene limpiar mas audio antes de elegir."""
        self.tell(0.0, "Comparando las frases.", force=True)
        ph = self._phrases()
        unsure = pick.group_speakers(ph)
        for k in {p.get("speaker") for p in ph}:
            pick.mark_shouts([p for p in ph if p.get("speaker") == k])
        self.stop.check()
        more = bool(self._order())
        chosen = self._who(ph, pick.speaker_groups(ph), more, unsure)
        if chosen is None:
            return False
        self._count_mine(ph, chosen)
        self.s["speaker"]["looked"] = True
        if more and self._wanted() < self.goal():
            return False
        mine = [p for p in ph if p.get("speaker") in chosen]
        self._enough(mine, ph)
        sel = pick.choose(mine, self.goal(), RECOMMENDED_SECONDS)
        keys = {s["n"]: s.get("sounds") or s["key"] for s in self.s["sources"] if s.get("key")}
        key = key_of([(p["ref"], keys[p["src"]]) for p in sel])
        old = self.s.get("selection") or {}
        if old.get("key") != key or not old.get("done") or "by" not in old or not all(os.path.isfile(f) for f in old["files"]):
            self.s["selection"] = {"key": key, "done": False}
            self.save()
            files = self._assemble(sel)
            by = {}
            for p in sel:
                by[str(p["src"])] = round(by.get(str(p["src"]), 0.0) + p["seconds"], 1)
            self.s["selection"] = {"key": key, "done": True, "files": files, "phrases": len(sel), "seconds": round(sum(p["seconds"] for p in sel), 1),
                                   "regular_seconds": round(sum(p["seconds"] for p in sel if p["label"] != pick.GOOD), 1), "by": by,
                                   "left_out": self._left_out(ph, chosen)}
        self.s["selection"]["from"] = self._choice()
        for s in self._alive():
            if s["state"] == "ready":
                s["state"] = "enough"
        self.tell(1.0, "Elegidas %d frases (%s)." % (self.s["selection"]["phrases"], minutes_text(self.s["selection"]["seconds"])), force=True)
        return True

    def _count_mine(self, ph, chosen):
        """Que parte de lo util de cada audio es de la persona elegida: de ahi sale cuanto falta y que audios van antes."""
        for s in self.s["sources"]:
            ps = [p for p in ph if p["src"] == s["n"] and p["label"] != pick.OUT]
            total = sum(p["seconds"] for p in ps)
            if total >= 5.0:
                s["mine"] = round(sum(p["seconds"] for p in ps if p.get("speaker") in chosen) / total, 3)

    def _who(self, ph, groups, more, unsure):
        """Que grupos son la voz que se quiere. Pregunta si hay mas de uno con peso y aun no se ha contestado.
        None: con lo que hay limpio no se puede decir nada todavia, y queda audio. unsure: puede que dos grupos sean
        la misma persona."""
        self.s["speaker"] = sp = self.s.get("speaker") or {}
        if not groups:
            return None if more else set()
        main, songs = pick.main_groups(groups), self._songs()
        big = pick.song_groups(groups) if songs else main
        every = big + [g for g in main if g not in big]
        # Cada grupo de ahora hereda la respuesta de las frases suyas que ya estaban cuando se pregunto.
        owner = self._owners(ph, sp) if sp.get("chosen") else {}
        if not owner:
            heard = {int(r.split(":")[0]) for rs in sp["refs"].values() for r in rs} if sp.get("chosen") else set()
            if any(s["n"] in heard for s, _ in self._order()):
                return None  # aun no se ha vuelto a limpiar nada de lo que se oyo entonces
            # La primera vez, o ya no queda ninguno de aquellos audios.
            if len(big) > 1 or sp.get("again") and len(groups) > 1:  # si quiere volver a elegir, los ve todos
                raise self._ask_who(ph, groups if sp.get("again") else every, set(), unsure)
            self.s["speaker"] = {"chosen": [big[0]["id"]], "refs": {big[0]["id"]: self._refs(ph, big[0])}}
            return {big[0]["speaker"]}
        votes = {g["speaker"]: [0.0, 0.0] for g in groups}
        for p in ph:
            if p.get("speaker") in votes and p["ref"] in owner:
                votes[p["speaker"]][owner[p["ref"]]] += p["seconds"]
        mine = {k for k, (no, yes) in votes.items() if yes > no}
        if songs:
            # Los grupos pequenos que no se ensenaron van con el que mas se les parece. Darlos por «otra persona» tiraba tres cuartas partes de
            # la voz de unas canciones en las que solo cantaba uno.
            known = [k for k, v in votes.items() if v != [0.0, 0.0]]
            heavy = {g["speaker"] for g in main}
            mine |= {k for k, near in pick.closest_groups(ph, known).items() if near in mine and k not in heavy}
        if not sp.get("asked") and sum(g["speaker"] in mine for g in main) > 1:
            raise self._ask_who(ph, every, set(), unsure)  # se eligio sola porque parecia una voz, y ahora se ve que no
        new = [g for g in main if votes[g["speaker"]] == [0.0, 0.0]]
        short = not more and sum(g["seconds"] for g in groups if g["speaker"] in mine) < min(self.goal(), RECOMMENDED_SECONDS)
        # En canciones no se sabe si lo nuevo es suyo hasta que se pregunta: descartarlo por pesar poco tiraba la cancion entera.
        if new and (short or not mine or songs or any(g["share"] >= NEW_VOICE_SHARE for g in new)):
            raise self._ask_who(ph, [g for g in groups if g in main or g["speaker"] in mine], mine, unsure, {g["speaker"] for g in new})
        first = sp["chosen"][0]
        sp["refs"][first] = sorted(set(sp["refs"][first]) | {_spot(p) for p in ph if p.get("speaker") in mine and p["ref"] not in owner})
        return mine

    @staticmethod
    def _refs(ph, g):
        return [_spot(p) for p in ph if p.get("speaker") == g["speaker"]]

    def _place(self, refs):
        """Las respuestas de la 1.14 van por numero de frase, y al limpiar otra vez el numero es el de otra. Se les pone donde estaba cada una."""
        seen = {}

        def put(r):
            v = r.split(":")
            if len(v) != 3:
                return r
            n, b, i = map(int, v)
            if (n, b) not in seen:
                d = read_json(self.sub("frases", "%03d_b%04d.json" % (n, b))) or {}
                seen[n, b] = {p.get("i"): p for p in d.get("phrases") or ()}
            p = seen[n, b].get(i)
            return _spot(dict(p, ref=r)) if p else None

        for c in refs:
            refs[c] = [r for r in map(put, refs[c]) if r]

    @staticmethod
    def _owners(ph, sp):
        """{frase: si es suya}, de las que caen donde ya se contesto. Manda lo ultimo que se dijo; lo quitado en preguntas anteriores, despues."""
        said = [[(r, c in sp["chosen"]) for c, rs in sp["refs"].items() for r in rs], [(r, False) for r in sp.get("out") or ()]]
        turns, out = [], {}
        for rows in said:
            by = {}
            for r, yes in rows:
                n, _b, _i, a, e = r.split(":")
                by.setdefault(int(n), []).append((float(a), float(e), yes))
            turns.append({n: np.array(v, np.float64) for n, v in by.items()})
        for p in ph:
            for by in turns:
                v = by.get(p["src"])
                if v is None:
                    continue
                on = np.clip(np.minimum(v[:, 1], p["end"]) - np.maximum(v[:, 0], p["start"]), 0, None)
                yes, no = float(on[v[:, 2] > 0].sum()), float(on[v[:, 2] == 0].sum())
                if yes + no >= 0.4 * (p["end"] - p["start"]):
                    out[p["ref"]] = yes > no
                    break
        return out

    def _ask_who(self, ph, big, mine, unsure, fresh=()):
        """Prepara la pregunta: por cada voz, cuanto habla y hasta tres trozos para escucharla."""
        for f in os.listdir(self.sub("muestras")):
            os.remove(self.sub("muestras", f))
        view = {s["n"]: s for s in self.s["sources"]}
        # Todos quedan apuntados, tambien los que no caben en la lista: si no, la proxima vez parecerian nuevos y se preguntaria sin fin.
        everyone, songs = big, self._songs()
        big = sorted(big, key=lambda g: (g["speaker"] in mine, -g["seconds"]))  # los nuevos, delante
        big = [g for i, g in enumerate(big) if i < 12 or g["speaker"] in mine]
        people = []
        for g in big:
            samples = []
            for i, p in enumerate(pick.sample_phrases(ph, g["speaker"])):
                x, sr = self._load(p)
                x = x[: int(8 * sr)]
                f = self.sub("muestras", "%s_%d.wav" % (g["id"], i + 1))
                with WavWriter(f, sr) as w:
                    w.write(pick.fade(x * pick.level_gain(p, p["level_db"], float(np.abs(x).max())), sr))
                s = view[p["src"]]
                samples.append({"path": f, "source": s["id"], "title": s["title"], "start": p["start"], "at": clock(p["start"]), "seconds": round(len(x) / sr, 1)})
            people.append({"id": g["id"], "seconds": g["seconds"], "minutes": round(g["seconds"] / 60, 1), "share": g["share"], "tone_hz": g["f0"],
                           "sources": [view[n]["id"] for n in g["sources"]], "chosen_before": g["speaker"] in mine, "new": g["speaker"] in fresh, "samples": samples})
        # Lo que ya se quito se queda quitado, aunque esta vez no salga en la lista por pesar poco.
        old = self.s.get("speaker") or {}
        out = set(old.get("out") or ()) | {r for c, rs in (old.get("refs") or {}).items() if old.get("chosen") and c not in old["chosen"] for r in rs}
        self.s["speaker"] = {"refs": {g["id"]: self._refs(ph, g) for g in everyone}, "chosen": None, "shown": [g["id"] for g in big], "out": sorted(out)}
        if len(everyone) > len(big):
            name = {g["speaker"]: g["id"] for g in everyone}
            near = pick.closest_groups(ph, [g["speaker"] for g in big])
            self.s["speaker"]["near"] = {name[k]: name[v] for k, v in near.items() if k in name}
        songs = songs and len(people) > 1
        if songs:
            who = self.consent["voice_owner"]
            t = ("%sHe juntado las frases que suenan parecido en %d grupos. Una misma persona sale en varios: más aguda, más grave o en otra "
                 "canción. Escúchalos, quita los que sean de otra persona (una colaboración, por ejemplo) y deja marcados todos los de %s."
                 % ("Hay grupos que antes no se habían oído. " if mine else "", len(people), who))
            return Need({"what": "speaker", "multiple": True, "unsure": unsure, "songs": True, "speakers": people, "message": t})
        if mine:
            t = "Ha aparecido otra voz que antes no se había oído."
        elif len(people) == 1:
            t = "La voz que elegiste no sale en estos audios, pero se oye otra."
        elif unsure:
            t = "No está claro cuántas personas hablan: hay %d grupos de frases que suenan distinto." % len(people)
        else:
            t = "Se oyen %d voces distintas." % len(people)
        who = self.consent["voice_owner"]
        t += " Escucha las muestras y elige cuál es la de %s. Si varias son la misma persona, elígelas todas." % who if len(people) > 1 else \
            " Escucha la muestra: si es la de %s, elígela. Si no, cambia los audios." % who
        return Need({"what": "speaker", "multiple": True, "unsure": unsure, "speakers": people, "message": t})

    def _enough(self, mine, ph):
        """Con poca voz limpia no sale una voz buena: se avisa, y por debajo de un minuto no se puede entrenar."""
        good = sum(p["seconds"] for p in mine if p["label"] == pick.GOOD)
        have = sum(p["seconds"] for p in mine if p["label"] != pick.OUT)
        chosen = {p.get("speaker") for p in mine}
        apart = sum(p["seconds"] for p in ph if p["label"] != pick.OUT and p.get("speaker") not in chosen)
        # Con tres minutos sale una voz, pero si se ha dejado fuera mas de lo que se usa puede ser por marcar solo una de las suyas.
        few = have < ASK_SECONDS or (self._songs() and have < min(self.goal(), RECOMMENDED_SECONDS) and apart > have)
        if not few or (have >= MIN_SECONDS and self.s["accepted"].get("more_audio")):
            return
        why = self._left_out(ph, chosen)[:3]
        # «Seguir sin quitar la musica» tiene vuelta atras: la proxima vez se vuelve a preguntar. Lo mismo si en una voz «sola» sonaba musica.
        dry = not self.tools.can_separate() and (self.s["accepted"].get("stems_model") == "skip" or any(s.get("mixed") and s.get("blind") for s in self._alive()))
        if dry:
            self.s["accepted"].pop("stems_model", None)
        if have < MIN_SECONDS:
            t = "Solo hay %s de voz que sirva y hace falta al menos 1 minuto (mejor 10). Añade más audios." % minutes_text(have)
        elif have < ASK_SECONDS:
            t = "Solo hay %s de voz que sirva. Con menos de 3 minutos la voz no se parecerá mucho. Añade más audios o sigue de todas formas." % minutes_text(have)
        else:
            t = "Con las voces que has marcado hay %s, y %s se han quedado fuera. Si alguna de esas también es suya, vuelve a elegir: cuanta más voz, mejor sale." \
                % (minutes_text(have), minutes_text(apart))
        if why:
            t += " Lo que más se ha descartado: %s." % "; ".join("«%s» (%s)" % (r["why"].rstrip("."), minutes_text(r["seconds"])) for r in why)
        raise Need({"what": "more_audio", "message": t, "good_seconds": round(good, 1), "usable_seconds": round(have, 1), "minimum_seconds": MIN_SECONDS,
                    "recommended_seconds": RECOMMENDED_SECONDS, "can_continue": have >= MIN_SECONDS, "reasons": why,
                    "apart_seconds": round(apart, 1), "no_stems": dry})

    @staticmethod
    def _left_out(ph, chosen):
        """Por que no se ha usado lo que no se ha usado: [{"why", "seconds"}], de mas a menos."""
        by = {}
        for p in ph:
            other = chosen is not None and p["label"] != pick.OUT and p.get("speaker") not in chosen
            why = p["why"] if p["label"] == pick.OUT else "Es la voz de otra persona." if other else None
            if why:
                by[why] = by.get(why, 0.0) + p["seconds"]
        return [{"why": k, "seconds": round(v, 1)} for k, v in sorted(by.items(), key=lambda t: -t[1])]

    def _load(self, p):
        with WavReader(self.sub("limpias", "%03d_b%04d.wav" % (p["src"], p["block"]))) as r:
            return r.read(p["at"], p["len"])[:, 0] / p.get("gain", 1.0), r.sr

    def _assemble(self, sel):
        """Junta las frases elegidas, todas al mismo volumen y con un silencio entre ellas, en archivos de 5 minutos."""
        for f in os.listdir(self.sub("elegidas")):
            os.remove(self.sub("elegidas", f))
        levels = {}
        for p in sel:
            levels.setdefault(p["src"], []).append(p["level_db"])
        files, w, cur, spots = [], None, None, []
        try:
            for k, p in enumerate(sel):
                self.stop.check()
                x, sr = self._load(p)
                if w is None or cur != p["src"] or w.frames > 300 * w.sr:
                    if w:
                        w.close()
                    files.append(self.sub("elegidas", "voz_%03d.wav" % (len(files) + 1)))
                    w, cur = WavWriter(files[-1], sr), p["src"]
                spots.append([len(files) - 1, round(w.frames / sr, 3), p["src"], p["start"], round(len(x) / sr, 3)])
                w.write(pick.fade(x * pick.level_gain(p, float(np.median(levels[cur])), float(np.abs(x).max())), sr))
                w.write(np.zeros(int(pick.SILENCE * sr), np.float32))
                self.tell(0.3 + 0.7 * (k + 1) / len(sel), "Juntando las frases elegidas.")
        finally:
            if w:
                w.close()
        write_json(self.sub("elegidas", "mapa.json"), spots)  # de que cancion y de que segundo salio cada frase
        return files

    # -------------------------------------------------------------- dataset
    def _dataset(self):
        sel, ds = self.s["selection"], self.s.get("dataset") or {}
        key, out = self._dataset_key(), os.path.join(self.dir, "dataset")
        if ds.get("key") != key or self.s["restart"] or (ds.get("done") and not os.path.isfile(os.path.join(out, "dataset.json"))):
            # Otras frases: el entrenamiento que hubiera era de otro dataset y no se puede continuar.
            if self.s["trained"]:
                self.tools.emit(event="notice", message="La voz se entrena otra vez desde el principio con los audios de ahora. La que ya tenías se guarda hasta que termine.")
            elif (self.s["train"] or {}).get("global_step"):
                self.tools.emit(event="notice", message="El entrenamiento empieza otra vez desde el principio, con los audios de ahora.")
            if os.path.isdir(out):
                shutil.rmtree(out)
            for f in CHECKPOINTS:
                with contextlib.suppress(FileNotFoundError):
                    os.remove(os.path.join(self.dir, "checkpoints", f))
            os.makedirs(out)
            self.s["dataset"] = ds = {"key": key, "done": False, "selection": sel, "made": self._made_of(), "quality": self.quality}
            self.s["train"] = self.s["trained"] = None
            self.s["restart"] = False
            self.save()
        if ds.get("done"):
            return
        self.tell(self._analyzed(ds), "Preparando las frases.", force=True)
        first = [True]

        def step(v, msg=None):
            if first[0] and ds.get("featured"):  # se retoma a medias: el ritmo se mide desde aqui
                self._phase_from, self._phase_start = v, time.monotonic()
            first[0] = False
            self.tell(v, msg)

        rep = self.tools.make_dataset(sel["files"], self.sr_name, out, ds, self.save, step, self.stop)
        ds.update(done=True, report=rep)

    # -------------------------------------------------------------- entrenar
    def _train(self):
        ck, epochs, flag = os.path.join(self.dir, "checkpoints", "latest.pt"), self.epochs(), self.sub("guarda.flag")
        n = max(1, self._pieces(self.s["dataset"]["report"]))
        tr = self.s.get("train") or {"batch": min(self.batch(), n)}
        if self._trained(tr, epochs) and os.path.isfile(ck):
            return
        steps = math.ceil(n / tr["batch"])
        if os.path.isfile(ck) and (tr.get("last") or {}).get("epoch", 0) >= epochs < tr.get("epochs", 0) and not tr.get("done"):
            # Iba con una tarjeta y sigue con el procesador, que no da para tantas. Si es que ahora ha pedido menos calidad, no le falta nada.
            self._cut = tr["epochs"] if self.quality == (self.s["dataset"].get("quality") or self.quality) else None
        tr.update(epochs=epochs, done=False, steps=steps)
        if not os.path.isfile(ck):
            tr["global_step"] = 0  # nada guardado: se empieza de cero
        self.s["train"] = tr
        self.save()
        epoch_s = steps * tr.get("sec_per_step", self.s["speed"]["step"]) + self._epoch_extra(n)
        # El entrenador solo guarda al acabar una vuelta: cada unos 5 minutos si son cortas. En las largas (con el procesador
        # pueden durar mas de media hora) se le pide una pausa cada SAVE_SECONDS y se le hace seguir: da el mismo resultado.
        req = {"run_dir": self.dir, "epochs": epochs, "batch_size": tr["batch"], "seed": int(self.req.get("seed", 1234)),
               "save_every": max(1, min(10, int(300.0 / max(1.0, epoch_s)))), "pause_file": flag, "auto": True}
        self.tell(tr.get("global_step", 0) / (steps * epochs), "Preparando el entrenamiento.", force=True)
        self._steps_now = 0
        while True:
            with contextlib.suppress(FileNotFoundError):
                os.remove(flag)
            self._saved = self._epoch_t = time.monotonic()
            status = self.tools.train(dict(req, resume=os.path.isfile(ck)), lambda ev: self._trainer_says(ev, tr, req))
            if self.stop.paused():
                raise Paused()
            if status != "paused":
                break
        tr["done"] = True

    def _trainer_says(self, ev, tr, req):
        """Traduce lo que cuenta el entrenador al evento de progreso, y le pide que pare o que guarde."""
        # Trae su propio calculo de lo que falta ("eta"): aqui ya va uno, que ademas cuenta el final.
        kind, info, epochs = ev.get("event"), {k: v for k, v in ev.items() if k not in ("event", "eta")}, req["epochs"]
        if kind == "step":
            self._steps_now += 1
            tr["global_step"] = ev["global_step"]
            if self._steps_now >= 4:  # los primeros pasos incluyen preparativos
                tr["sec_per_step"] = ev["sec_per_step"]
            if self._steps_now == 1:
                self._epoch_t = time.monotonic() - ev.get("sec_per_step", 0.0)
            self.tell(ev["global_step"] / (tr["steps"] * epochs), "Vuelta %d de %d." % (ev["epoch"], epochs), train=dict(tr.get("view") or {}, **info))
        elif kind == "epoch":
            self._epoch_ends(info, tr, epochs)
            if info["epoch"] % req["save_every"] == 0:
                self._saved = time.monotonic()
        elif kind == "notice":
            self.tools.emit(event="notice", message=ev.get("message", ""))
        elif kind == "progress" and not self._steps_now:
            self.tell(self._phase_value, str(ev.get("stage") or "").rstrip(".") + ".")
        late = kind == "step" and ev["step"] < ev["steps"] and time.monotonic() - self._saved > SAVE_SECONDS
        if self.stop.paused() or late:
            open(req["pause_file"], "w").close()  # lo mira al acabar cada paso y cada vuelta

    def _epoch_ends(self, info, tr, epochs):
        now = time.monotonic()
        extra = max(0.0, now - self._epoch_t - float(info.get("seconds") or 0.0))
        if self._steps_now >= tr["steps"]:  # vuelta entera hecha en esta sesion: lo que no son pasos (probar la voz y guardar)
            tr["epoch_extra"] = round(extra if "epoch_extra" not in tr else 0.7 * tr["epoch_extra"] + 0.3 * extra, 3)
        self._epoch_t = now
        real = str(info.get("preview") or "")[:-4] + "_real.wav"
        if os.path.isfile(real):  # las mismas frases en la voz de verdad, para comparar
            info["preview_real"] = real
        view = dict(tr.get("view") or {}, **{k: info[k] for k in KEEP if info.get(k) is not None})
        tr.update(view=view, last=info, stopped=bool(info.get("stopped")))
        self.save()
        self.tell(self._phase_value, _epoch_message(info, epochs), force=True, train=dict(view, **info, epochs=epochs))

    def _advice(self, sel, before):
        """Que se puede hacer para que la voz salga mejor. before: con que se hizo la que ya habia, si es la misma."""
        if self._late:
            return ["%s en esta voz porque ya se estaba entrenando. Para usarlo%s, pulsa «Añadir audio y mejorarla»."
                    % (("«%s» no ha entrado" % self._late[0], "") if len(self._late) == 1 else ("%d audios no han entrado" % len(self._late), "s"))]
        if self._changed:
            return ["Lo que has cambiado en los audios no cuenta en esta voz, porque ya se estaba entrenando. Para usarlo, pulsa «Añadir audio y mejorarla»."]
        if self.req.get("only"):
            return []
        best, more = self.quality == "best", any(s.get("mine", 1.0) >= 0.1 for s, _ in self._order())
        if self._ready:
            if [self.goal(), self.epochs()] != [before["goal"], before["epochs"]]:
                return ["Esta voz ya estaba entrenada con más calidad («%s»), así que se queda como estaba." % before["label"]]
            return ["Esta voz ya estaba entrenada con estos audios. Para mejorarla, añade más%s." % ("" if best or not more else " o elige una calidad mayor")]
        useless = [s for s in self.s["sources"] if self._unused(s)]
        if before and useless:
            return ["Los audios nuevos no han cambiado la voz: en la lista está el motivo de cada uno." if len(useless) > 1 else
                    "«%s» no ha cambiado la voz. %s" % (useless[0]["title"], self._unused(useless[0]))]
        idle = [s["title"] for s in self.s["sources"] if s["state"] == "enough" and not s.get("done")]
        if idle:
            who = "«%s» no ha hecho falta" % idle[0] if len(idle) == 1 else "%d audios no han hecho falta" % len(idle)
            return ["%s: con esta calidad basta con %s de voz.%s" % (who, minutes_text(self.goal()), "" if best else " Para aprovechar más audio, elige una calidad mayor.")]
        if sel["seconds"] < RECOMMENDED_SECONDS:
            return ["Con más voz saldría mejor, y queda audio sin usar: elige una calidad mayor." if more and not best else
                    "Con más audio saldría mejor: lo ideal son 10 minutos o más de voz limpia."]
        return []

    # -------------------------------------------------------------- exportar
    def _output(self, ex):
        """Donde se guarda la voz. Si ya hay una con ese nombre de otro entrenamiento, no se pisa: se numera."""
        if self.req.get("output"):
            return os.path.abspath(self.req["output"])
        base, k = os.path.join(self.dir, "export", file_name(self.name)), 1
        while True:
            out = base + ("" if k == 1 else " (%d)" % k) + ".surgevoice"
            if not os.path.exists(out) or (ex.get("output") == out and ex.get("dataset") == self.s["dataset"]["key"]):
                return out
            k += 1

    def _export_key(self, out, inside=("manner", "flow")):
        """inside: lo que se guarda con la voz ademas de ella. Hasta la 1.15, nada; hasta la 1.17, su manera de cantar sin el ritmo."""
        return key_of(self.s["dataset"]["key"], self.s["train"].get("epochs"), self.s["train"].get("global_step"), out, self.name, self.consent, *inside)

    def _exported(self, whole=False):
        """La voz ya esta guardada tal como se pide. whole: y con todo lo que se le guarda ahora."""
        ex = self.s.get("export") or {}
        out = self._output(ex)
        keys = [self._export_key(out)] + ([] if whole else [self._export_key(out, ("manner",)), self._export_key(out, ())])
        return ex.get("key") in keys and os.path.isfile(out)

    def _has_files(self):
        return all(os.path.isfile(os.path.join(self.dir, *f)) for f in TRAINED_FILES)

    def _export(self):
        ex = self.s.get("export") or {}
        out = self._output(ex)
        key = self._export_key(out)
        if self._exported(whole=True) or self._exported() and not self._has_files():
            return ex["result"]
        self._hear_again()
        self.tell(0.0, "Guardando la voz.", force=True)
        os.makedirs(os.path.dirname(out), exist_ok=True)
        kept = self._keep_old(ex, out)
        stem = os.path.splitext(os.path.basename(out))[0]
        req = {"run_dir": self.dir, "name": self.name, "creator": str(self.req.get("creator") or ""), "consent": consent_for_model(self.consent),
               "app_version": str(self.req.get("app_version") or ""), "output": out,
               "export_dir": self.req.get("export_dir") or os.path.join(self.dir, "export", stem + " (RVC)")}
        if self.req.get("only") == "manner":
            req["must"] = "manner"  # si no sale, la voz se queda como esta y se dice que ha pasado
        try:
            res = self.tools.export(req, lambda ev: self.tell(ev["value"], (ev.get("stage") or "Guardando la voz") + ".") if ev.get("event") == "progress" else None)
        except Exception:
            if kept:  # la de antes sigue en su sitio
                with contextlib.suppress(OSError):
                    os.remove(kept)
            raise
        if "manner" not in res:  # no se ha podido medir como canta: la voz vale, y la proxima vez se intenta otra vez
            key = self._export_key(out, ())
        self.s["export"] = {"key": key, "output": out, "dataset": self.s["dataset"]["key"], "result": res, "kept": kept}
        self.tell(1.0, "Voz guardada.", force=True)
        return res

    def _keep_old(self, ex, out):
        """Mejorar una voz no borra la que ya habia: se guarda en la carpeta del entrenamiento por si gustaba mas."""
        if ex.get("output") != out or not os.path.isfile(out):
            return None
        folder = os.path.join(self.dir, "anteriores")
        os.makedirs(folder, exist_ok=True)
        kept = free_path(os.path.join(folder, os.path.basename(out)))
        shutil.copy2(out, kept)
        return kept

    def _finish(self, out):
        t, sel = self.s["timing"], self.s["selection"]
        spent = sum(t["spent"].values())
        t["total"] = round(spent, 1)
        for k in ("at_start", "after_listening"):
            if t.get(k):
                t[k + "_error_percent"] = round(100.0 * (t[k] - spent) / spent, 1)
        t["by_phase"] = {k: {"forecast": t["forecast"].get(k), "spent": round(t["spent"][k], 1)} for k in PHASE_NAMES if k in t["spent"]}
        self.s["finished"], before = True, self.s["trained"]  # solo sigue ahi si las frases son las de antes
        if not self._ready:
            for s in self.s["sources"]:
                s.pop("owed", None)
            # Si se ha acabado una a medias, cuenta con lo que se empezo: lo que llego despues sigue siendo nuevo para la proxima vez.
            made, q = (self.s["dataset"]["made"], self.s["dataset"].get("quality") or self.quality) if self._keep else (self._made_of(), self.quality)
            self.s["trained"] = dict(made, goal=self.goal(q) if self._keep else self.goal(), label=QUALITIES[q]["label"],
                                     epochs=0 if self._cut or (self.s["train"].get("last") or {}).get("epoch", 0) > self.epochs() else self.epochs())
        self.save()
        tips = self._advice(sel, before)
        if self._cut:
            tips.insert(0, "Con el procesador se queda en la vuelta %d de %d, que ya vale. Con la tarjeta otra vez puesta, «Añadir audio y mejorarla» da las que faltan."
                        % (self.s["train"]["last"]["epoch"], self._cut))
        if sel["regular_seconds"] > 0.3 * sel["seconds"]:
            tips.append("Buena parte de las frases no son del todo limpias. Con grabaciones más claras la voz mejora mucho.")
        cut = [s["title"] for s in self.s["sources"] if s.get("mixed") and (s.get("plan") or {}).get("music_left")]
        if cut and not self._ready:
            who, whole = ("«%s»" % cut[0], "lo entero") if len(cut) == 1 else ("%d audios marcados como voz sola" % len(cut), "los enteros")
            tips.append("En %s suena música debajo y solo se ha usado lo que no la lleva. Para aprovechar%s, elige «Quitar la música» en %s."
                        % (who, whole, "ese audio" if len(cut) == 1 else "ellos"))
        tr, ids = self.s["train"], {str(s["n"]): s["id"] for s in self.s["sources"]}
        kept = self.s["export"].get("kept")
        if kept and not self._ready:
            tips.append("La versión anterior no se ha borrado: está en la carpeta «anteriores» de este entrenamiento.")
        if tr.get("stopped"):
            tips.append("El entrenamiento paró solo en la vuelta %d de %d porque la voz ya no mejoraba." % (tr["last"]["epoch"], tr["epochs"]))
        view = tr.get("view") or {}
        return {"status": "done", "output": out["output"], "previous": kept, "pth": out.get("pth"), "index": out.get("index"), "epochs": out.get("epochs"),
                "best_epoch": out.get("best_epoch"), "stopped_early": bool(tr.get("stopped")), "range": out.get("range"),
                **({"manner": out["manner"]} if "manner" in out else {}),
                "preview": view.get("preview"), "preview_real": view.get("preview_real"),
                "voice_seconds": sel["seconds"], "phrases": sel["phrases"], "by_source": {ids[n]: v for n, v in sel["by"].items() if n in ids}, "left_out": sel["left_out"], "clean_files": sel["files"],
                "sources": [self._source_view(s) for s in self.s["sources"]], "tips": tips,
                "can_choose_again": any("otra persona" in self._unused(s) for s in self.s["sources"]),
                "timing": {"estimated_seconds": t.get("at_start"), "estimated_after_listening": t.get("after_listening"), "actual_seconds": round(spent, 1),
                           "error_percent": t.get("at_start_error_percent"), "error_after_listening_percent": t.get("after_listening_error_percent"), "by_phase": t["by_phase"]},
                "message": "Tu voz «%s» está lista. Se ha entrenado con %s de voz limpia." % (self.name, minutes_text(sel["seconds"]))}


def _spot(p):
    """Una frase, para acordarse de ella: su numero y donde esta (segundos de su audio)."""
    return "%s:%.2f:%.2f" % (p["ref"], p["start"], p["end"])


def _sung(m):
    """Una cancion, y no alguien hablando con musica de fondo. Si no se sabe a cuanto suena, se da por cancion."""
    return bool(m) and (m.get("db") is None or m["db"] > pick.SONG_DB)


def _audio(s):
    """Huella de un audio de la lista: el archivo y que se hace con el."""
    return key_of(s.get("mark"), s.get("as") or s["opts"])


def _alone(s):
    """Es la voz sola: lo dice la persona, y no se ha oido musica debajo."""
    return bool(s["opts"].get("alone")) and not s.get("mixed")


def _as_voice(sounds):
    """Clave de un bloque puntuado como voz sola, a partir de la de como suena."""
    return key_of(sounds, "voz sola")


def _useful(ph):
    """Segundos de frases buenas y regulares de un bloque."""
    return {k: round(sum(p["seconds"] for p in ph if p["label"] == label), 2) for k, label in (("good_seconds", pick.GOOD), ("regular_seconds", pick.REGULAR))}


def _may_separate(s):
    """Puede que haya que quitarle la musica: esta por escuchar (o se escucho sin poder comprobarlo), o ya se sabe que la lleva. De uno marcado
    como voz sola solo se cuenta si ya se ha oido musica en el y la persona ha dicho que se la quite (entonces se escucha otra vez)."""
    if s.get("plan") and not s.get("blind"):
        return any(s["sep"])
    return s["opts"]["music"] != "no" or bool(s.get("mixed")) and not s.get("plan")


def _same_work(o, s):
    """Se marca como voz sola algo en lo que el separador ya encontro musica, o se le quita la marca: sigue siendo una cancion y lo hecho vale.
    Si no, una casilla marcada sin querer tiraba horas de limpieza. s["as"] recuerda con que se hizo."""
    was, now, song = o.get("opts") or {}, s["opts"], (o.get("report") or {}).get("music")
    if not song or not o.get("plan") or any(was.get(k) != now[k] for k in ("noise", "echo")):
        return False
    if now.get("alone") and was.get("music") != "no":
        s["mixed"] = True
    elif o.get("mixed") and now["music"] == (o.get("as") or {"music": "auto"})["music"]:
        s["mixed"] = False
    else:
        return False
    s["as"] = o.get("as") or was
    return True


def _epoch_message(info, epochs):
    """Como va la voz, en palabras. El entrenador guarda aparte la mejor vuelta y para solo si ya no mejora."""
    t, best = "Vuelta %d de %d terminada." % (info["epoch"], epochs), info.get("best_epoch")
    if info.get("stopped"):
        return "La voz ya no mejora: el entrenamiento termina aquí y se guarda la vuelta %d, que es la mejor." % best
    if info.get("best"):
        return t + " La voz ha mejorado."
    return t + (" La mejor hasta ahora es la vuelta %d." % best if best else "")


def block_env(env, a, b):
    """Niveles cada 50 ms de un bloque (al menos uno)."""
    i = min(int(a / clean.ENV), max(0, len(env) - 1))
    return env[i : max(i + 1, int(math.ceil(b / clean.ENV)))]


def time_cleaning(seconds=4):
    """(limpiar y puntuar, quitar eco) en segundos de calculo por segundo de audio, medido aqui y ahora."""
    sr = 48000
    t = np.arange(seconds * sr) / sr
    noise = 0.003 * np.random.RandomState(1).standard_normal(len(t))
    x = (0.1 * np.sin(2 * np.pi * 150 * t) * (np.sin(2 * np.pi * 0.7 * t) > 0) + noise).astype(np.float32)
    clean.clean_block(x[None, : 2 * sr], sr, {"noise": "yes"})  # la primera vez carga tablas: no cuenta
    t0 = time.monotonic()
    clean.clean_block(x[None], sr, {"noise": "yes"})
    pick.phrases_of_block(x, sr, 0.0)
    t1 = time.monotonic()
    clean.reduce_echo(x, sr)
    return (t1 - t0) / seconds, (time.monotonic() - t1) / seconds


def cannot_read(e):
    """Por que no se puede usar un audio y que se puede hacer, en palabras."""
    if isinstance(e, UserError):
        return str(e)
    if isinstance(e, FileNotFoundError):
        return "No se encuentra el archivo. Puede que lo hayas movido o borrado: vuelve a añadirlo."
    if isinstance(e, PermissionError):
        return "No hay permiso para leer el archivo. Ciérralo en otros programas o cópialo a otra carpeta."
    if isinstance(e, WavError):
        return "No se puede leer: %s. Vuelve a descargarlo o conviértelo a WAV." % str(e).rstrip(".")
    return "No se puede leer. Puede que esté dañado: vuelve a descargarlo o a copiarlo."


# ----------------------------------------------------- limpiar un audio suelto
def clean_file(path, output, tools, music="auto", noise="auto", echo="auto", progress=lambda v, m: None, opened=lambda w: None):
    """Deja la voz limpia de un audio entero en 'output' (WAV de 24 bits), para escucharla o descargarla. Si ya hay un
    archivo con ese nombre no lo pisa: numera. opened: recibe el archivo a medias, para poder cerrarlo si se cancela."""
    opts = {"music": clean.parse_choice(music), "noise": clean.parse_choice(noise), "echo": clean.parse_choice(echo)}
    if not path or not output:
        raise UserError("Falta el audio que hay que limpiar o dónde guardar el resultado.")
    if os.path.exists(path) and os.path.exists(output) and os.path.samefile(path, output):
        raise UserError("La voz limpia no se puede guardar encima del audio original. Elige otro nombre.")
    output = free_path(os.path.abspath(output))
    try:
        src = clean.Source(path)
    except (OSError, ValueError) as e:
        raise UserError(cannot_read(e)) from e
    try:
        sep = tools.separator() if opts["music"] != "no" else None
        rep = clean.analyze(src, sep, opts["music"], lambda v: progress(0.15 * v, "Escuchando el audio."))
        if rep.get("problem"):
            raise UserError(rep["problem"])
        env = rep.pop("env")
        rep.pop("clip")
        plan, notes = clean.make_plan(rep, separator=sep is not None, **opts)
        blocks = clean.plan_blocks(env, src.seconds)
        gain = min(10 ** ((pick.LEVEL_DB - rep["level_db"]) / 20.0), 10.0)
        fade, tail = int(0.03 * src.sr), np.zeros(0, np.float32)
        with WavWriter(output + ".tmp", src.sr) as w:
            opened(w)
            for i, (a, b) in enumerate(blocks):
                x, lead, count = clean.read_block(src, a, b)
                more = min(count + (fade if i + 1 < len(blocks) else 0), x.shape[1] - lead)
                use = clean.needs_separation(block_env(env, a, b), rep["level_db"], plan)
                y, _, _ = clean.clean_block(x, src.sr, plan, lead, more, sep, use)
                n = min(len(tail), len(y))
                if n:  # cada bloque se limpia por su cuenta: fundido de 30 ms para que no se note la union
                    r = np.linspace(0.0, 1.0, n, dtype=np.float32)
                    y[:n] = y[:n] * r + tail[:n] * (1 - r)
                tail = y[count:].copy()
                w.write(_soft_top(y[:count] * gain))
                progress(0.15 + 0.85 * (i + 1) / len(blocks), "Limpiando, minuto %s." % clock(b))
        replace(output + ".tmp", output)
    finally:
        src.close()
        with contextlib.suppress(OSError):  # solo queda si algo ha fallado
            os.remove(output + ".tmp")
    return {"output": output, "seconds": round(src.seconds, 2), "notes": notes, "plan": plan, "report": {k: v for k, v in rep.items() if k != "probes"}}


def _soft_top(y):
    """Subir el volumen no puede volver a saturar: a partir de -1 dBFS se dobla la punta en vez de cortarla."""
    over = np.abs(y) > 0.89
    y[over] = np.sign(y[over]) * (0.89 + 0.1 * np.tanh((np.abs(y[over]) - 0.89) / 0.1))
    return y
