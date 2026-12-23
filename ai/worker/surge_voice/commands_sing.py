"""Órdenes del trabajador para que una voz entrenada cante una letra (RICJURAM STUDIOS). Mismo protocolo que
voice_worker.py: una línea JSON por aviso.

  sing        la petición que prepara services/song            canta cada parte y la deja en su WAV
  sing-check  {"guide_dir"}                                    qué falta para poder cantar, sin usar internet
  sing-get    {"guide_dir", "cancel_file"?}                    baja lo que falte de la voz guía y lo comprueba

sing y sing-get paran en menos de dos segundos cuando aparece "cancel_file". sing no deja nada a medias; sing-get guarda
lo que lleve bajado para seguir por ahí la próxima vez. Todo se hace en este equipo: no se envía ni la letra ni el audio.

Se carga al instante: ni NumPy, ni LiteRT, ni PyTorch se tocan hasta que hacen falta."""
import contextlib
import errno
import gc
import hashlib
import http.client
import os
import re
import shutil
import ssl
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import zipfile
from importlib import metadata

from .autobase import Stop, UserError, no_memory, replace

LITERT = "ai-edge-litert"
PACKAGES = (LITERT, "backports-strenum", "flatbuffers", "ml-dtypes", "protobuf", "tqdm", "typing-extensions",
            "numpy")
REQUIREMENTS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "requirements-guia.txt")
PIP = ["-m", "pip", "install", "--disable-pip-version-check", "--no-input", "--progress-bar", "off", "--only-binary=:all:"]
PIP_MB, REDO_MB = 20, 35  # lo que baja pip con el motor de voz ya instalado, y si hay que ponerlo todo otra vez
LICENSES = [
    {"name": "Scylla's Band v4 (voz guía)", "license": "Apache-2.0", "url": "https://huggingface.co/spybyscript/scyllasband"},
    {"name": "Vocos (dentro de la voz guía)", "license": "MIT, © 2023 Charactr Inc.", "url": "https://github.com/gemelo-ai/vocos"},
    {"name": "LiteRT", "license": "Apache-2.0", "url": "https://github.com/google-ai-edge/LiteRT"},
]
TRIES = 5  # veces que se retoma una descarga cortada antes de rendirse
PORTAL = ("Si esta wifi pide entrar en una página (hotel, aeropuerto, trabajo), ábrela en el navegador y entra. Después vuelve "
          "a intentarlo: seguirá por donde iba.")
AGENT = "SURGE-STUDIO-AI"


def register(worker):
    worker.COMMANDS["sing"] = lambda req: cmd_sing(worker, req)
    worker.COMMANDS["sing-check"] = lambda req: worker.emit(event="result", **check(req.get("guide_dir")))
    worker.COMMANDS["sing-get"] = lambda req: cmd_get(worker, req)


# ---------------------------------------------------------------- qué hay y qué falta
def installed():
    out = {}
    for name in PACKAGES:
        try:
            out[name] = metadata.version(name)
        except metadata.PackageNotFoundError:
            out[name] = ""
    return out


def wanted():
    """Versiones que fija requirements-guia.txt."""
    try:
        with open(REQUIREMENTS, encoding="utf-8") as f:
            return dict(re.findall(r"^([A-Za-z0-9_.-]+)==([0-9][\w.]*)", f.read(), re.M))
    except OSError:
        return {}


def works():
    """Si la pieza que ejecuta la voz guía arranca de verdad: puede constar como instalada y tener archivos rotos o de menos.
    Se prueba en otro proceso, porque una biblioteca cortada a la mitad no da un error: cierra el programa de golpe."""
    flags = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}
    code = "import sys; sys.path[:] = %r; import ai_edge_litert.interpreter" % sys.path
    try:
        return subprocess.run([sys.executable, "-I", "-c", code], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, timeout=60, **flags).returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


def check(guide_dir):
    """Fotografía de lo que hace falta para cantar, sin usar internet. No mira los modelos base ni la voz: eso ya lo
    dicen «check» e «inspect»."""
    from .guide import FILES, broken

    now, asked = installed(), wanted()
    missing = [n for n in PACKAGES if not now[n]]
    redo = not missing and not (now[LITERT] == asked.get(LITERT, now[LITERT]) and works())
    if redo:
        missing = [LITERT]
    if missing and not asked:
        raise UserError("A esta copia del estudio le falta un archivo y no se puede instalar la voz guía. Vuelve a descargar "
                        "el programa e instálalo encima: tus proyectos no se tocan.")
    files = broken(guide_dir) if guide_dir else list(FILES)
    left = sum(FILES[n][0] - _have(guide_dir, n) for n in files)
    out = {
        "ready": not missing and not files, "missing": missing,
        "packages": {n: {"installed": now[n], "wanted": asked.get(n, "")} for n in PACKAGES},
        # A lo que ya consta como instalado pip no le toca nada si no se le obliga.
        "install_args": PIP + ["--force-reinstall"] * redo + ["-r", REQUIREMENTS],
        "install_mb": REDO_MB if redo else PIP_MB if missing else 0,
        "files": [{"name": n, "bytes": FILES[n][0]} for n in files], "download_mb": round(left / 1e6, 1),
        "guide_dir": guide_dir or "", "licenses": LICENSES,
    }
    out["message"] = _message(out, redo)
    return out


def _message(state, redo):
    if redo and not state["files"]:
        return ("La pieza para cantar está dañada o es de otra versión. Pulsa instalar para ponerla otra vez: unos %d MB."
                % REDO_MB)
    if state["missing"] and state["files"]:
        return "Falta instalar la voz guía para cantar letras: unos %d MB." % round(state["install_mb"] + state["download_mb"])
    if state["missing"]:
        return "Falta una pieza para cantar letras: unos %d MB. Pulsa instalar." % state["install_mb"]
    if state["files"]:
        size = str(state["download_mb"]).replace(".", ",") if state["download_mb"] >= 1 else "menos de 1"
        return "Falta descargar la voz guía: %s MB." % size
    return "Todo listo para cantar letras."


def _have(folder, name):
    """Bytes de un archivo que ya están bajados a medias."""
    try:
        from .guide import FILES

        return min(FILES[name][0], os.path.getsize(_path(folder, name) + ".part"))
    except (OSError, TypeError):
        return 0


def _path(folder, name):
    return os.path.join(folder, *name.split("/"))


# ---------------------------------------------------------------- descarga
@contextlib.contextmanager
def _saving():
    """Un fallo del disco al guardar la voz guía, dicho para que se sepa qué hacer."""
    try:
        yield
    except OSError as e:
        if e.errno == errno.ENOSPC:
            raise UserError("No queda sitio en el disco. Libera espacio y vuelve a intentarlo: la descarga seguirá por donde "
                            "iba.") from e
        raise UserError("No se puede escribir en la carpeta de la voz guía. Comprueba que existe y que no está protegida, y "
                        "vuelve a intentarlo.") from e


def cmd_get(worker, req):
    from .guide import FILES, URL, broken

    folder = req.get("guide_dir")
    if not folder:
        raise UserError("Falta decir en qué carpeta se guarda la voz guía.")
    say, stop, _ = _watched(worker, req, lambda: None)
    try:
        with _saving():
            os.makedirs(folder, exist_ok=True)
        files = broken(folder)
        total = sum(FILES[n][0] for n in files)
        left = total - sum(_have(folder, n) for n in files)
        if files and shutil.disk_usage(folder).free < left + 50e6:
            raise UserError("No queda sitio en el disco para la voz guía. Libera %d MB y vuelve a intentarlo."
                            % round(left / 1e6 + 50))
        done = 0
        for name in files:
            size, sha = FILES[name]

            def told(n, stage="", before=done):
                n += before
                stage = stage or "Descargando la voz guía (%d de %d MB)" % (n / 1e6, total / 1e6)
                say(event="progress", stage=stage, value=round(n / total, 4))

            fetch((req.get("url") or URL) + name, _path(folder, name), size, sha, told)
            done += size
        state = check(folder)
        if state["files"]:
            raise UserError("La voz guía no ha quedado bien guardada. Comprueba que se puede escribir en la carpeta y vuelve a "
                            "intentarlo.")
    finally:
        stop.close()
    say(event="result", status="done", **state)


def _context():
    """Certificados del sistema y, si está, la lista de Mozilla: a un Windows recién instalado le faltan algunos."""
    context = ssl.create_default_context()
    with contextlib.suppress(ImportError, OSError):
        import certifi

        context.load_verify_locations(cafile=certifi.where())
    return context


def _ours(r, have, size):
    """¿Lo que llega es el archivo pedido? La wifi de un hotel contesta a todo con su página de entrada."""
    span = re.match(r"bytes (\d+)-\d+/(\d+)", r.headers.get("Content-Range") or "")
    if r.status == 206 and span:
        return (int(span[1]), int(span[2])) == (have, size)
    length = r.headers.get("Content-Length")
    return r.headers.get_content_type() != "text/html" and length in (None, str(size - have if r.status == 206 else size))


def fetch(url, dest, size, sha, told, what="la voz guía"):
    """Baja un archivo. Si se corta, sigue por donde iba; solo se llama como debe cuando está entero y es el oficial.
    told(bytes, aviso="") cuenta cómo va; 'what' es lo que se está bajando, para los mensajes."""
    part, failed, last = dest + ".part", None, 0.0
    with _saving():
        os.makedirs(os.path.dirname(dest), exist_ok=True)
    for turn in range(TRIES):
        have = os.path.getsize(part) if os.path.isfile(part) else 0
        if have > size:
            os.remove(part)
            have = 0
        if have == size:
            break
        if turn:
            wait = min(8, 2 ** (turn - 1))
            told(have, "La descarga se ha parado. Se reintenta en %d s (%d de %d)" % (wait, turn + 1, TRIES))
            time.sleep(wait)
        headers = dict({"User-Agent": AGENT}, **({"Range": "bytes=%d-" % have} if have else {}))
        ask = urllib.request.Request(url, headers=headers)
        try:
            with urllib.request.urlopen(ask, timeout=30, context=_context() if url.startswith("https") else None) as r:
                if not _ours(r, have, size):  # antes de tocar lo que ya se llevaba bajado
                    raise UserError("En vez de %s ha llegado otra cosa. " % what + PORTAL)
                more = r.status == 206  # si el servidor no sabe seguir, manda el archivo desde el principio
                have = have if more else 0
                with _saving():  # directo al disco, sin guardar nada en memoria: al cancelar, el programa se cierra de golpe
                    f = open(part, "ab" if more else "wb", buffering=0)
                with f:
                    while have <= size and (b := r.read(1 << 18)):
                        with _saving():
                            f.write(b)
                        have += len(b)
                        if time.time() - last > .25 or have == size:
                            last = time.time()
                            told(min(have, size))
        except urllib.error.HTTPError as e:
            failed = e
            if e.code in (401, 403, 404, 410):
                break
        except (http.client.HTTPException, OSError) as e:
            if isinstance(getattr(e, "reason", e), ssl.SSLCertVerificationError):
                raise UserError("Quien contesta no es el servidor de %s. Mira que la fecha del ordenador esté bien. " % what
                                + PORTAL) from e
            failed = e
    if not os.path.isfile(part) or os.path.getsize(part) != size:
        why = "se ha cortado la conexión"
        if isinstance(failed, urllib.error.HTTPError):
            why = "el servidor ha respondido con el error %d" % failed.code
        raise UserError("No se ha podido descargar %s: %s. Comprueba internet y vuelve a intentarlo: seguirá por "
                        "donde iba." % (what, why)) from failed
    with open(part, "rb") as f:
        same = hashlib.file_digest(f, "sha256").hexdigest() == sha
    if not same:
        os.remove(part)
        raise UserError("Lo que ha llegado (%s) está dañado o no es lo oficial, así que se ha borrado. Vuelve a intentarlo." % what)
    with _saving():
        replace(part, dest)


# ---------------------------------------------------------------- parar
def _watched(worker, req, clean):
    """(avisar, vigilante, sellar). Un cálculo largo no se puede interrumpir: al cancelar, otro hilo recoge y cierra el
    programa. Después de sellar ya no se para: se están guardando las voces y quedarse a medias sería peor que acabar."""
    lock, sealed = threading.Lock(), threading.Event()

    def say(**event):
        with lock:
            worker.emit(**event)

    def seal():
        with lock:
            sealed.set()

    def cancelled():
        threading.Timer(1.0, lambda: sealed.is_set() or os._exit(0)).start()  # por si algo se atasca al recoger
        lock.acquire()  # el otro hilo ya no dice nada más
        if sealed.is_set():
            lock.release()
            return
        clean()
        worker.emit(event="result", status="cancelled", message="Cancelado.")
        os._exit(0)

    return say, Stop("", req.get("cancel_file"), cancelled), seal


# ---------------------------------------------------------------- cantar
BAD_VOICE = ("No se puede abrir la voz «%s»: el archivo está dañado o es de una versión más nueva del programa. Elige otra o "
             "vuelve a añadirla en Voice Lab.")
BAD_INDEX = "El índice de esta voz falta o está dañado. Elige otro o quítalo: sin él también canta."


def look(req):
    """Lo que se puede saber de la voz sin cargarla: que está y que está entera. Así se sabe antes de cantar nada, y la voz no
    ocupa sitio (medio giga, con PyTorch) mientras canta la guía."""
    path, index = req.get("model") or "", req.get("index")
    if not os.path.isfile(path):
        raise UserError("No se encuentra la voz entrenada. Elígela otra vez en Voice Lab.")
    whole = not path.lower().endswith(".surgevoice")  # los .pth antiguos no son un ZIP: se sabrá al abrirlos
    try:
        if zipfile.is_zipfile(path):
            with zipfile.ZipFile(path) as z:
                whole = z.testzip() is None
    except Exception:  # noqa: BLE001  (según dónde esté el daño, zipfile falla de una manera distinta)
        whole = False
    if not whole:
        raise UserError(BAD_VOICE % os.path.basename(path))
    if index and not os.path.isfile(index):
        raise UserError(BAD_INDEX)


class Voice:
    """La voz entrenada. Es el conversor del proyecto en modo natural, con el tono que se le dé. No carga nada hasta open()."""

    def __init__(self, worker, req, say):
        from .singer import NATURAL

        self.worker, self.req, self.say = worker, req, say
        self.rate = float(req.get("index_rate", .5))
        self.natural = dict(NATURAL, **(req.get("natural") or {}))

    def open(self):
        """Primero lo que puede venir mal y al final HuBERT, que es lo que más tarda."""
        import torch

        from .pipeline import Converter

        self.torch = torch
        if int(self.req.get("threads") or 0) > 0:
            torch.set_num_threads(int(self.req["threads"]))
        self.device = self.worker.pick_device(self.req.get("device", "auto"))
        self.synth, self.info, index, manifest = self._model()
        self.index = self._index(index)
        self.range = self.worker._voice_range(self.req, manifest)
        fits = True
        try:
            self._load()
        except Exception as e:  # noqa: BLE001
            if not self._can_do_without(e):
                raise
            fits = False
        if not fits:  # fuera del except: dentro, el propio error sujeta la memoria de la gráfica
            self._to_cpu("La GPU no tiene sitio para la voz: se canta con la CPU, más despacio.")
            self._load()
        self.converter = Converter(self.hubert, None, self.device)
        return self

    def _load(self):
        self.worker.apply_gpu_limits(self.req, self.device)
        self.synth.to(self.device)
        self.hubert, _ = self.worker._load_base(self.req["base_dir"], self.device, need_rmvpe=False)

    def _can_do_without(self, e):
        """La gráfica se ha quedado sin memoria y se puede seguir sin ella."""
        return self.device == "cuda" and self.worker.is_oom(e) and self.req.get("cpu_fallback", True)

    def _to_cpu(self, why):
        gc.collect()
        self.torch.cuda.empty_cache()
        self.say(event="notice", message=why)
        self.device = "cpu"

    def _model(self):
        try:
            out = self.worker.load_voice_model(self.req["model"])
        except Exception as e:
            if no_memory(e):
                raise
            raise UserError(BAD_VOICE % os.path.basename(self.req["model"])) from e
        if not out[1]["f0"]:
            raise UserError("Esta voz no sabe entonar. Elige otra o vuelve a entrenarla.")
        return out

    def _index(self, index):
        """El índice que trae la voz o, si no trae, el que diga la petición."""
        from .pipeline import Index

        path = self.req.get("index")
        if index is None and not path:
            return None
        try:
            if index is None:
                import faiss

                with open(path, "rb") as f:  # lo abre Python: faiss, en Windows, puede no entender las rutas con tildes
                    index = faiss.read_index(faiss.PyCallbackIOReader(f.read))
            index = Index(index=index)
        except Exception as e:
            if no_memory(e):
                raise
            raise UserError(BAD_INDEX) from e
        if index.dim != (768 if self.info["version"] == "v2" else 256):
            raise UserError("El índice no es de esta voz. Elige el suyo o quítalo.")
        return index

    def convert(self, audio, sr, pitch, act, seed, out_sr):
        try:
            return self._convert(audio, sr, pitch, act, seed, out_sr)
        except Exception as e:  # noqa: BLE001
            if not self._can_do_without(e):
                raise
        self._to_cpu("La GPU se ha quedado sin memoria: el resto se canta con la CPU, más despacio.")
        self.converter.device = "cpu"
        self.synth.to("cpu")
        self.hubert.to("cpu")
        return self._convert(audio, sr, pitch, act, seed, out_sr)

    def _convert(self, audio, sr, pitch, act, seed, out_sr):
        import numpy as np

        from .singer import PAD

        take = self.converter.prepare(audio, sr, f0=False, natural=self.natural, pad=PAD)
        take["act"], take["pitch"] = act, np.pad(pitch, take["margin"])
        return self.converter.render(take, self.synth, self.info["version"], out_sr, 0.0, self.index, self.rate,
                                     float(self.req.get("protect", .33)), float(self.req.get("rms_mix", .25)),
                                     int(self.req.get("speaker", 0)), seed, natural=self.natural)


def _threads(req):
    """Hilos de la voz guía. Sin decirle cuántos, la mitad de los del procesador: con los dos de cada núcleo va peor."""
    return int(req.get("threads") or 0) or max(1, min(8, (os.cpu_count() or 2) // 2))


def cmd_sing(worker, req):
    """Canta la petición entera. Contrato: LEEME.md de la pieza."""
    began = time.time()
    os.environ["OPENBLAS_NUM_THREADS"] = "1"  # antes de cargar NumPy: con matrices pequeñas, repartir entre hilos es peor
    if int(req.get("threads") or 0) > 0:
        for k in ("OMP_NUM_THREADS", "MKL_NUM_THREADS"):
            os.environ[k] = str(int(req["threads"]))
    look(req)
    if not worker.base_status(req.get("base_dir") or "")["ready"]:
        raise UserError("Faltan los modelos base. Instala el motor de Voice Lab.")
    state = check(req.get("guide_dir"))
    if not state["ready"]:
        raise UserError(state["message"])
    if req.get("device") == "cuda":  # si no la hay, mejor saberlo ahora que con la canción entera ya cantada por la guía
        try:
            worker.pick_device("cuda")
        except ValueError as e:
            raise UserError(str(e)) from e
    from .guide import Guide
    from .singer import Singer

    half, leaving = [], threading.Event()

    def clean():
        leaving.set()
        for track in half:
            track.drop()

    say, stop, seal = _watched(worker, req, clean)
    try:
        voice = Voice(worker, req, say)
        out = Singer(req, say, half, seal).run(lambda: Guide(req["guide_dir"], _threads(req)), voice.open)
    except Exception as e:
        if leaving.is_set():
            time.sleep(5)  # ha fallado porque el otro hilo está cerrando el programa: que termine él
        if no_memory(e):
            raise UserError("El ordenador se ha quedado sin memoria. Cierra otros programas y vuelve a intentarlo.") from e
        raise
    finally:
        stop.close()
    say(event="result", status="done", device=voice.device, elapsed=round(time.time() - began, 1), **out)
