"""Lo que la voz automatica necesita alrededor (RICJURAM STUDIOS): comprobar el permiso, poner el tiempo en
palabras, guardar el estado sin que se pueda quedar a medias y parar cuando se pide.

No sabe nada de audio ni de modelos."""
import contextlib
import datetime
import hashlib
import json
import os
import re
import threading
import time


class Paused(Exception):
    """Se ha pedido pausa: todo lo hecho ya esta en disco."""


class UserError(ValueError):
    """Error con un mensaje listo para ensenar: que ha pasado y que hacer."""


class EngineError(Exception):
    """Falla el motor (un modelo danado, por ejemplo), no un audio: seguir con el siguiente no arregla nada."""


class Need(Exception):
    """Hace falta que la persona decida algo. 'data' es el evento need."""

    def __init__(self, data):
        super().__init__(data["message"])
        self.data = data


def no_memory(e):
    """El ordenador se ha quedado sin memoria. PyTorch no usa MemoryError: lo dice en el texto, y en Windows con otras
    palabras. LiteRT (la voz guía), con las suyas."""
    t = str(e).lower()
    return isinstance(e, MemoryError) or any(x in t for x in (
        "can't allocate memory", "not enough memory", "failed with error '12'", "xnnpack", "out of memory"))


def card_failed(e):
    """Ha fallado la tarjeta grafica (o su controlador), no el audio. Despues de esto no vuelve a ir hasta empezar de nuevo."""
    t = str(e).lower()  # solo los errores de PyTorch: los de archivos llevan su nombre, y hay canciones que se llaman «Que me sacuda»
    return isinstance(e, RuntimeError) and any(x in t for x in ("cuda", "cudnn", "cufft", "cublas")) and "out of memory" not in t


# ------------------------------------------------------------------- textos
def human_time(seconds):
    """Duracion en palabras, redondeada a lo que se puede prometer."""
    m = max(0.0, seconds) / 60.0
    if m < 0.75:
        return "menos de 1 minuto"
    if m >= 10:
        m = 5 * round(m / 5) if m < 60 else 10 * round(m / 10)
    m = max(1, int(round(m)))
    if m < 60:
        return "%d minuto%s" % (m, "" if m == 1 else "s")
    h, m = divmod(m, 60)
    if h >= 10:
        h, m = h + (m >= 30), 0
    if h >= 48:
        d, h = divmod(h, 24)
        return "%d días%s" % (d, "" if h == 0 else " y %d hora%s" % (h, "" if h == 1 else "s"))
    t = "%d hora%s" % (h, "" if h == 1 else "s")
    return t + (" y %d minutos" % m if m else "")


def eta_text(seconds, at_most=False):
    t = human_time(seconds)
    if t.startswith("menos"):
        return "Queda menos de 1 minuto."
    one = t.startswith("1 ")
    if at_most:
        return "%s como mucho %s." % ("Queda" if one else "Quedan", t)
    if one:
        return "Queda alrededor de %s." % t
    return "Quedan %s %s." % ("unas" if t.split()[1].startswith("hora") else "unos", t)


def minutes_text(seconds):
    s = int(round(seconds))
    if s < 60:
        return "%d s" % s
    if s >= 600:
        return "%d min" % round(s / 60)
    return "%d min %02d s" % (s // 60, s % 60) if s % 60 else "%d min" % (s // 60)


def clock(seconds):
    s = int(seconds)
    return "%d:%02d:%02d" % (s // 3600, s // 60 % 60, s % 60) if s >= 3600 else "%d:%02d" % (s // 60, s % 60)


def now_iso():
    return datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0).isoformat()


def file_name(name):
    return "".join(c for c in name if c.isalnum() or c in " -_").strip() or "Mi voz"


# ------------------------------------------------------------------ permiso
def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def check_consent(c):
    """Sin un permiso completo no se abre ni un audio. Devuelve el permiso tal como se guarda en auto.json."""
    if not isinstance(c, dict):
        raise UserError("Falta el permiso. Di de quién es la voz y confirma que puedes usarla.")
    basis = c.get("basis")
    if basis not in ("own", "written_permission"):
        raise UserError("Falta decir por qué puedes usar esta voz: porque es tuya o porque tienes permiso por escrito.")
    owner = str(c.get("voice_owner") or "").strip()
    if not owner:
        raise UserError("Falta el nombre de la persona dueña de la voz. Escríbelo para seguir.")
    if c.get("confirmed") is not True:
        raise UserError("Falta marcar la casilla que confirma que puedes usar esta voz.")
    date = str(c.get("date") or "").strip()
    try:
        datetime.datetime.fromisoformat(date.replace("Z", "+00:00"))
    except ValueError:
        raise UserError("La fecha del permiso no es válida. Vuelve a confirmar el permiso.") from None
    out = {"basis": basis, "voice_owner": owner[:120], "confirmed": True, "date": date}
    doc = c.get("document")
    if basis == "written_permission" and not doc:
        raise UserError("Falta el documento del permiso de %s. Pega el mensaje donde te lo da, o añade una captura, una foto o un PDF." % owner)
    if doc:
        doc = doc if isinstance(doc, dict) else {}
        path, sha = str(doc.get("path") or ""), str(doc.get("sha256") or "").lower()
        if not path or not re.fullmatch(r"[0-9a-f]{64}", sha):
            raise UserError("El documento del permiso está incompleto. Vuelve a añadirlo.")
        if not os.path.isfile(path):
            raise UserError("No se encuentra el documento del permiso: «%s». Vuelve a añadirlo." % os.path.basename(path))
        if sha256_file(path) != sha:
            raise UserError("El documento del permiso ha cambiado desde que lo añadiste. Vuelve a añadirlo.")
        out["document"] = {"path": os.path.abspath(path), "sha256": sha}
    return out


def consent_for_model(c):
    """Lo que viaja dentro del modelo: de quien es la voz y con que permiso, sin la carpeta del ordenador. "document" es
    el nombre del archivo, que es lo que lee la biblioteca de voces; su huella va aparte. Se anaden los campos de las
    versiones anteriores (own_voice, authorized, statement y confirmed_at)."""
    own = c["basis"] == "own"
    out = {k: c[k] for k in ("basis", "voice_owner", "confirmed", "date")}
    if c.get("document"):
        out.update(document=os.path.basename(c["document"]["path"]), document_sha256=c["document"]["sha256"])
    who = "que es quien la entrena" if own else "que ha dado permiso por escrito"
    out.update(own_voice=own, authorized=not own, confirmed_at=c["date"], statement="La voz es de %s, %s." % (c["voice_owner"], who))
    return out


# -------------------------------------------------------------- en el disco
def replace(tmp, path):
    """Pone tmp en el sitio de path. En Windows no se puede si otro programa lo tiene abierto: el antivirus, un instante;
    OneDrive, lo que tarde en subirlo. Se insiste, y se prueba tambien la forma nueva, que si puede con quien solo lee."""
    for i in range(40):
        try:
            os.replace(tmp, path)
            return
        except PermissionError as e:
            if os.name == "nt" and _swap_open(tmp, path):
                return
            if i == 39:
                raise PermissionError("Otro programa tiene abierto «%s» y no deja guardarlo. Si esa carpeta es de OneDrive, "
                                      "pausa la sincronización y dale a seguir." % os.path.basename(path)) from e
            time.sleep(0.1)


def _swap_open(tmp, path):
    """El cambio con la semantica de POSIX (Windows 10 de 2016 en adelante). True si ha podido."""
    import ctypes

    try:
        k = ctypes.WinDLL("kernel32")
        k.CreateFileW.restype = ctypes.c_void_p
        k.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_void_p]
        k.SetFileInformationByHandle.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_ulong]
        k.CloseHandle.argtypes = [ctypes.c_void_p]
        name = os.path.abspath(path)
        size = len(name.encode("utf-16-le"))

        class Rename(ctypes.Structure):  # FILE_RENAME_INFO
            _fields_ = [("flags", ctypes.c_ulong), ("root", ctypes.c_void_p), ("size", ctypes.c_ulong), ("name", ctypes.c_wchar * (size // 2 + 1))]

        h = k.CreateFileW(tmp, 0x00110000, 7, None, 3, 0, None)  # DELETE y SYNCHRONIZE; compartido; tiene que existir
        if h in (None, ctypes.c_void_p(-1).value):
            return False
        try:
            what = Rename(3, None, size, name)  # cambiar el que haya, aunque este abierto
            return bool(k.SetFileInformationByHandle(h, 22, ctypes.byref(what), ctypes.sizeof(what)))
        finally:
            k.CloseHandle(h)
    except (AttributeError, OSError, ValueError):
        return False


def free_path(path):
    """El mismo nombre si esta libre; si no, "nombre (2).wav". Asi nunca se pisa un archivo que ya estaba."""
    (base, ext), k = os.path.splitext(path), 1
    while os.path.exists(path):
        k += 1
        path = "%s (%d)%s" % (base, k, ext)
    return path


def write_json(path, data, indent=None):
    """Escritura atomica: o queda el archivo nuevo entero o sigue el de antes."""
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=True, indent=indent)
        f.flush()
        os.fsync(f.fileno())
    replace(tmp, path)


def read_json(path, patience=3.0):
    """El objeto guardado, o None si no esta o no se entiende (entonces se rehace). Si esta y no se deja leer (otro programa lo tiene
    cogido, o OneDrive lo guarda solo en la nube) se insiste, y si no hay forma se dice: darlo por perdido borraba horas de entrenamiento."""
    end = time.monotonic() + patience
    while True:
        try:
            with open(path, "r", encoding="utf-8") as f:
                d = json.load(f)
            return d if isinstance(d, dict) else None
        except (FileNotFoundError, NotADirectoryError, ValueError):
            return None
        except OSError as e:
            if time.monotonic() >= end:
                raise UserError("No se puede leer «%s»: otro programa lo tiene cogido, o la carpeta es de OneDrive y no hay conexión. Ciérralo y "
                                "dale a seguir: lo hecho no se pierde." % os.path.basename(path)) from e
            time.sleep(0.2)


def key_of(*parts):
    return hashlib.sha256(json.dumps(parts, sort_keys=True, ensure_ascii=True).encode()).hexdigest()[:16]


@contextlib.contextmanager
def only_one(path):
    """Dos entrenamientos a la vez en la misma carpeta se pisarian. El cerrojo se suelta solo si el proceso muere."""
    f = open(path, "a+b")
    try:
        try:
            if os.name == "nt":
                import msvcrt

                f.seek(0)
                msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl

                fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            raise UserError("Esta voz ya se está entrenando en otra ventana. Espera a que termine o páusala allí.") from None
        yield
    finally:
        f.close()


# ------------------------------------------------------------------- parar
class Stop:
    """Pausa: un archivo que se mira en cada tramo de trabajo. Cancelar: otro archivo que vigila un hilo aparte,
    porque un calculo largo no se puede interrumpir de otra forma y hay que salir en menos de 2 s."""

    def __init__(self, pause_file, cancel_file, on_cancel):
        self.pause_file, self.cancel_file, self.on_cancel = pause_file or "", cancel_file or "", on_cancel
        self._end = threading.Event()
        if self.cancel_file:
            threading.Thread(target=self._watch, daemon=True).start()

    def _watch(self):
        while not self._end.wait(0.2):
            if os.path.exists(self.cancel_file):
                self.close()  # si el aviso se quedara ahi, la proxima vez se cancelaria sola
                self.on_cancel()
                return

    def paused(self):
        return bool(self.pause_file) and os.path.exists(self.pause_file)

    def check(self):
        if self.paused():
            raise Paused()

    def close(self):
        self._end.set()
        for f in (self.pause_file, self.cancel_file):
            if f:
                with contextlib.suppress(OSError):
                    os.remove(f)
