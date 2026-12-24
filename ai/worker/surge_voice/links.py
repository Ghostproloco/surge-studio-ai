"""Audio desde enlaces: los vídeos propios o los de quien haya dado permiso.

  parse_links(texto)   saca los enlaces de un texto pegado, quita repetidos y dice por qué no vale cada rechazado
  info(enlace)         título, canal, duración, licencia... sin bajar nada
  download(...)        el mejor audio disponible, con progreso, topes, cancelable y reanudable

Quien habla con la web es yt-dlp, pero en un proceso aparte (links_child.py): así se puede parar en seco aunque la
web se quede colgada, y un archivo raro que tumbe el decodificador no se lleva por delante el resto de la lista.
Este módulo solo usa la biblioteca estándar y se carga al instante.

Lo que NO se hace, a propósito: ni cookies ni inicio de sesión, ni saltarse DRM, pagos, edad, región o vídeos
privados, ni leer la configuración o los complementos de yt-dlp que haya en el equipo."""
import datetime
import hashlib
import ipaddress
import json
import os
import queue
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unicodedata
import urllib.parse
import uuid

from .links_errors import LinkError

TEST_LOCAL = "SURGE_LINKS_TEST_LOCAL"  # solo para las pruebas automáticas: deja usar 127.0.0.1
MAX_LINKS = 200          # enlaces por pegado
MAX_TEXT = 200000        # letras por pegado
MAX_URL = 4096           # letras de un enlace: las direcciones firmadas largas rondan las 2000
MAX_LIST = 100           # vídeos que se enseñan de una lista
DEFAULT_LIMITS = {"max_minutes": 180, "max_mb": 1024}
WORK_PREFIX = ".surge-enlaces-"  # carpetas de trabajo, una por enlace, junto a lo que se guarda: mover es instantáneo
LOCK = "candado"
WAV = "salida.tmp"       # sin .wav: a medias, ningún otro paso debe tomarlo por un audio de la carpeta
QUIET_SECONDS = 5        # si la web no da señales en este tiempo, se avisa de que se está esperando
MAX_MEMORY_MB = 800      # tope del proceso aparte. Lo normal son 60-90; un trozo de vídeo enorme, 450
KEEP_PARTIAL_DAYS = 7    # lo que quedó a medias por un corte se guarda este tiempo para poder seguir
MAX_FOLDER = 170         # Windows no pasa de 260 letras por ruta; el resto es para la carpeta de trabajo y los nombres

# ---------------------------------------------------------------- permisos

RIGHTS = {
    "own": "Declaro que este vídeo es mío y que puedo usar su audio.",
    "written_permission": "Declaro que tengo permiso por escrito de quien tiene los derechos para usar este audio.",
    "open_license": "Declaro que la licencia de este vídeo permite descargarlo y usar su audio.",
}


def check_rights(rights):
    """Sin una declaración completa no se baja nada. Devuelve lo que se guarda junto al audio."""
    rights = rights if isinstance(rights, dict) else {}
    basis = rights.get("basis")
    if basis not in RIGHTS or rights.get("confirmed") is not True:
        raise LinkError("rights")
    out = {"basis": basis, "confirmed": True,
           "statement": clean_text(rights.get("statement"), 500) or RIGHTS[basis], "declared_at": _now()}
    note = clean_text(rights.get("note"), 500)  # por ejemplo, quién dio el permiso y cuándo
    if note:
        out["note"] = note
    return out


# ---------------------------------------------------------------- sacar enlaces de un texto

# Caracteres que no se ven y llegan al copiar de chats: anchura cero, marcas de dirección, BOM.
_INVISIBLE = re.compile("[\u00ad\u200b-\u200f\u202a-\u202e\u2060-\u2069\ufeff]")
# Una ruta puede llevar espacios: llega hasta el final de la línea o hasta el siguiente enlace.
_REST = r"(?:(?!https?://|\s(?:www\.|(?:m\.)?youtu))[^\n\"<>|*?])*"
_LOCAL_PATH = re.compile(
    r"(?<![^\s\"'(\u00ab\u201c])(?:"
    r"[A-Za-z]:[\\/](?!/)" + _REST +                                  # C:\Mi música\a.mp4
    r"|\\\\[^\s\\/\"<>|*?]+\\" + _REST +                               # \\servidor\carpeta\a.mp4
    r"|(?:~|/(?:home|Users|mnt|media|tmp|var|opt|root|Volumes|storage|sdcard))/" + _REST + ")")
_FILE_URL = re.compile(r"(?<![A-Za-z0-9])file:[^\s\"<>]*", re.I)
_SEPARATORS = re.compile("[\\s\"'`<>|^{}\u00ab\u00bb\u201c\u201d\u2018\u2019\u2039\u203a]+")
# Los «(?<!...)» del principio no son un adorno: sin ellos se probaría desde cada letra de una palabra interminable
# y un pegado de 200.000 letras seguidas dejaría la app parada varios minutos.
_SCHEME = re.compile(r"(?<![a-z0-9+.-])[a-z][a-z0-9+.-]*://", re.I)
_OTHER_SCHEME = re.compile(r"(?:^|[^a-z0-9])(?:javascript|vbscript|data|blob|magnet|view-source):\S", re.I)
# Sin https:// delante solo se admite lo que claramente es una dirección: www.algo.com o algo.com/ruta con una
# terminación corriente (así "Sr.Juan/Ana" no se toma por una web).
_TLD = ("com|net|org|es|tv|be|io|co|me|fm|eu|info|app|dev|mx|ar|cl|pe|ve|uy|ec|us|uk|fr|de|it|pt|cat|gal|eus|edu|gob|"
        "gov|audio|music|video|link|gg|ly|cc|to|page|site|online|store|studio|art|club|live|world|xyz|ai")
_BARE = re.compile(r"(?<![a-z0-9.-])(?:www\.[a-z0-9-]+(?:\.[a-z0-9-]+)*\.[a-z]{2,}(?::\d+)?(?:[/?#]\S*)?"
                   r"|(?:[a-z0-9-]+\.)+(?:" + _TLD + r")(?::\d+)?/\S+)", re.I)
_CLOSERS = {")": "(", "]": "[", "}": "{"}
_HTTP = re.compile(r"https?://", re.I)
_YT_START = re.compile(r"https?://(?:[a-z]+\.)?(?:youtube(?:-nocookie|kids)?\.com|youtu\.be)/", re.I)
# Tras estos signos (o una letra) lo que viene es otro enlace. No están «=», «?» ni «/»: ahí suele ir uno dentro de otro.
_GLUE = re.compile(r"[a-z0-9_,;.!()\[\]&*\u2026-]", re.I)

_TRACKING = re.compile(r"(?:utm_\w+|fbclid|gclid|dclid|yclid|msclkid|igshid|igsh|mc_cid|mc_eid|_hsenc|_hsmi)$", re.I)
_SHARE_ID = {"soundcloud.com", "open.spotify.com"}  # aquí «si» solo identifica a quien comparte

_YT_HOSTS = {"youtube.com", "www.youtube.com", "m.youtube.com", "music.youtube.com", "youtu.be", "www.youtu.be",
             "youtube-nocookie.com", "www.youtube-nocookie.com", "youtubekids.com", "www.youtubekids.com",
             "studio.youtube.com", "gaming.youtube.com"}
_YT_ID = re.compile(r"[0-9A-Za-z_-]{11}(?![0-9A-Za-z_-])")  # puede llevar algo pegado detrás: ID&t=3, ID%0A
_YT_PERSONAL = {"WL", "LL", "LM", "HL"}


def parse_links(text):
    """Enlaces de un texto cualquiera. Devuelve:
      links     [{"url", "key", "site", "kind": "video"|"playlist"|"page", "playlist"}] sin repetidos y en orden
      repeated  [{"text", "url"}]
      rejected  [{"text", "code", "message"}]
    key identifica el vídeo aunque el enlace esté escrito de otra forma (youtu.be, shorts, móvil, rastreadores)."""
    text = _INVISIBLE.sub("", unicodedata.normalize("NFC", str(text or "")[:MAX_TEXT]))
    text = text.replace("\r", "\n")
    links, repeated, rejected, seen, refused = [], [], [], set(), set()

    def reject(fragment, error):
        fragment = clean_text(_hide_password(fragment[:MAX_URL]), 120)
        if fragment not in refused and len(refused) < MAX_LINKS:
            refused.add(fragment)
            rejected.append({"text": fragment, "code": error.code, "message": error.message})

    def local(match):
        reject(match.group(0).strip(), LinkError("local_file"))
        return " "

    text = _FILE_URL.sub(local, text)
    text = _LOCAL_PATH.sub(local, text)
    for candidate in _candidates(text):
        if len(links) >= MAX_LINKS:
            rejected.append({"text": "", "code": "too_many",
                             "message": LinkError("too_many", limit=MAX_LINKS).message})
            break
        try:
            link = parse_one(candidate)
        except LinkError as e:
            reject(candidate, e)
            continue
        if link["key"] in seen:
            repeated.append({"text": clean_text(candidate, 120), "url": link["url"]})
        else:
            seen.add(link["key"])
            links.append(link)
    return {"links": links, "repeated": repeated, "rejected": rejected}


def _candidates(text):
    """Trozos del texto que son, o quieren ser, un enlace."""
    for token in _SEPARATORS.split(text):
        for piece in _unglue(token):
            start = _SCHEME.search(piece)
            if len(piece) > MAX_URL:
                if start:
                    yield piece[start.start():]  # parse_one dirá que no vale
            elif start:
                yield _trim(piece[start.start():])
            elif _OTHER_SCHEME.search(piece):
                yield _trim(piece)
            else:
                bare = _BARE.search(piece)
                if bare and "@" not in piece[:bare.end()].split("/")[0]:  # ana@correo.com/... no es un enlace
                    yield _trim(bare.group(0))


def _unglue(token):
    """Separa los enlaces pegados sin espacio (a.com/1,https://a.com/2), salvo que uno vaya dentro de otro
    (?url=https://...). Los de YouTube solo llevan otro dentro como valor: tras cualquier otro signo se corta."""
    start, link = 0, None  # dónde empieza el trozo y dónde el enlace que lleva
    for found in _HTTP.finditer(token):
        at = found.start()
        before = token[at - 1:at]
        if link is not None and _YT_START.match(token, link):
            cut = before != "="
        else:
            cut = bool(_GLUE.match(before))
        if cut:
            yield token[start:at].rstrip("&")
            start = at
        if cut or link is None:
            link = at
    yield token[start:]


def _trim(url):
    """Quita la puntuación de la frase que se ha quedado pegada al final, sin romper los paréntesis del enlace."""
    while url:
        last = url[-1]
        if last in ".,;:!?*([{\u2026\u00bf\u00a1":
            url = url[:-1]
        elif last in _CLOSERS and url.count(last) > url.count(_CLOSERS[last]):
            url = url[:-1]
        else:
            break
    return url


def _hide_password(url):
    return re.sub(r"(://)[^/@\s]*@", r"\1***@", url)


def parse_one(url):
    """Un solo enlace, comprobado y escrito siempre igual. Lanza LinkError si no vale."""
    url = _INVISIBLE.sub("", str(url or "")).strip()
    # Un enlace copiado del código de una página trae «&amp;» por «&». Los demás códigos de HTML no se tocan: «&timestamp=»
    # o «&region=» se convertirían en «×tamp=» y «®ion=», y una dirección firmada ya no valdría.
    url = re.sub(r"&(?:(?:amp|#0*38|#x0*26);)+", "&", url, flags=re.I)
    if len(url) > MAX_URL:
        raise LinkError("bad_link")
    if re.match(r"file:", url, re.I) or _LOCAL_PATH.match(url):
        raise LinkError("local_file")
    if not re.match(r"[a-z][a-z0-9+.-]*:", url, re.I) or _BARE.match(url):
        url = "https://" + url
    if not re.match(r"https?://", url, re.I):
        raise LinkError("scheme")
    if re.search(r"[\s\x00-\x1f\\]", url):
        raise LinkError("bad_link")
    try:
        parts = urllib.parse.urlsplit(url)
        host, port = (parts.hostname or "").rstrip(".").lower(), parts.port
    except ValueError:
        raise LinkError("bad_link") from None
    if parts.username is not None or parts.password is not None:
        raise LinkError("credentials")
    problem = host_problem(host)
    if problem:
        raise LinkError(problem)
    if host in _YT_HOSTS:
        return _youtube(host, parts)
    return _any_site(parts, host, port)


def host_problem(host):
    """None si es un servidor de internet; si no, el motivo. Se usa al pegar y también en cada petición."""
    host = (host or "").strip("[]").rstrip(".").lower()
    if not host:
        return "bad_link"
    if os.environ.get(TEST_LOCAL) == "1" and host == "127.0.0.1":
        return None
    address = _as_address(host)
    if address is not None:
        return None if is_public(address) else "local_address"
    if host == "localhost" or host.endswith((".localhost", ".local", ".lan", ".home", ".internal", ".intranet",
                                             ".corp", ".localdomain", ".home.arpa")):
        return "local_address"
    if "." not in host:
        return "local_address"  # nombres cortos como http://nas/ solo existen en la red de casa
    try:
        ascii_host = host.encode("idna").decode("ascii") if not host.isascii() else host
    except UnicodeError:
        return "bad_link"
    if not re.fullmatch(r"(?:[a-z0-9_](?:[a-z0-9_-]{0,61}[a-z0-9_])?\.)+[a-z0-9-]{2,63}", ascii_host):
        return "bad_link"
    return None


def _as_address(host):
    """Direcciones IP escritas de cualquier forma: 127.0.0.1, 127.1, 2130706433, 0x7f000001, 0177.0.0.1, ::1."""
    try:
        return ipaddress.ip_address(host.split("%")[0])
    except ValueError:
        pass
    parts = host.split(".")
    if len(parts) > 4 or not all(re.fullmatch(r"0x[0-9a-f]+|[0-9]+", p) for p in parts):
        return None
    try:
        nums = [int(p, 16) if p.startswith("0x") else int(p, 8) if len(p) > 1 and p[0] == "0" else int(p)
                for p in parts]
    except ValueError:
        return None
    value = nums[-1]
    for i, n in enumerate(nums[:-1]):
        value += n << (24 - 8 * i)
    return ipaddress.ip_address(value) if value < 1 << 32 else None


_INTERNET6 = ipaddress.ip_network("2000::/3")  # las únicas IPv6 repartidas en internet
_NAT64 = ipaddress.ip_network("64:ff9b::/96")  # redes móviles que solo dan IPv6: dentro va la IPv4 de la web


def is_public(address):
    """True si la dirección es de internet y no del propio equipo ni de una red privada, tampoco si va dentro de una IPv6."""
    if address.version == 6:
        if address.ipv4_mapped or address in _NAT64:
            address = ipaddress.ip_address(int(address) & 0xFFFFFFFF)
        elif address not in _INTERNET6:
            return False
    return address.is_global and not address.is_multicast


def _youtube(host, parts):
    query = urllib.parse.parse_qs(parts.query)
    path = [p for p in parts.path.split("/") if p]
    first = path[0].lower() if path else ""
    video = playlist = None
    if host.endswith("youtu.be"):
        video = path[0] if path else None
    elif host == "studio.youtube.com":  # quien sube el vídeo suele copiar el enlace de aquí
        video = path[1] if first == "video" and len(path) > 1 else None
    elif first == "watch":
        video = (query.get("v") or path[1:2] or [None])[0]
        if not video and "list" not in query:
            raise LinkError("truncated")
    elif first == "embed" and path[1:2] == ["videoseries"]:
        pass
    elif first in ("shorts", "live", "embed", "v", "e"):
        video = path[1] if len(path) > 1 else ""
    elif first == "clip":
        raise LinkError("clip")
    elif first == "redirect" and query.get("q"):  # enlace a otra web desde la descripción de un vídeo
        return parse_one(query["q"][0])
    elif first.startswith("@") or (first in ("channel", "c", "user") and len(path) > 1):
        size = 1 if first.startswith("@") else 2
        tab = path[size].lower() if len(path) > size and path[size].lower() in ("shorts", "streams") else "videos"
        channel = "/".join(path[:size])
        return {"url": "https://www.youtube.com/%s/%s" % (channel, tab), "site": "YouTube", "kind": "playlist",
                "key": "youtube:%s/%s" % (urllib.parse.unquote(channel).lower() if size == 1 else channel, tab),
                "playlist": ""}
    lists = [x for x in query.get("list", []) if re.fullmatch(r"[\w-]+", x)]
    if lists:
        playlist = lists[0]
    if video is not None:
        found = _YT_ID.match(video)
        if not found:
            raise LinkError("truncated")
        video = found.group(0)
        # Las listas RD (mezclas) las inventa YouTube sobre la marcha y las personales piden cuenta: no se ofrecen.
        useful = playlist if playlist and playlist not in _YT_PERSONAL and not playlist.startswith("RD") else None
        return {"url": "https://www.youtube.com/watch?v=" + video, "key": "youtube:" + video, "site": "YouTube",
                "kind": "video", "playlist": _playlist_url(useful) if useful else ""}
    if playlist:
        if playlist in _YT_PERSONAL:
            raise LinkError("personal_list")
        return {"url": _playlist_url(playlist), "key": "youtube:list:" + playlist, "site": "YouTube",
                "kind": "playlist", "playlist": ""}
    raise LinkError("not_video")


def _playlist_url(playlist):
    return "https://www.youtube.com/playlist?list=" + playlist


def _any_site(parts, host, port):
    share = host.removeprefix("www.").removeprefix("m.") in _SHARE_ID
    # Se quitan los rastreadores y lo demás se deja letra por letra: hay firmas delicadas.
    kept = "&".join(p for p in parts.query.split("&") if not _TRACKING.match(p.partition("=")[0])
                    and not (share and p.startswith("si=")))
    query = urllib.parse.parse_qsl(kept, keep_blank_values=True)
    netloc = "[%s]" % host if ":" in host else host
    if port and port != {"http": 80, "https": 443}[parts.scheme.lower()]:
        netloc += ":%d" % port
    fragment = parts.fragment if parts.fragment.startswith(("!", "/")) else ""
    url = urllib.parse.urlunsplit((parts.scheme.lower(), netloc, parts.path or "/", kept, fragment))
    key = urllib.parse.urlunsplit(("", netloc.removeprefix("www."), parts.path.rstrip("/"),
                                   urllib.parse.urlencode(sorted(query)), fragment)).lstrip("/")
    return {"url": url, "key": key, "site": host.removeprefix("www."), "kind": "page", "playlist": ""}


# ---------------------------------------------------------------- nombres de archivo

_RESERVED = re.compile(r"(?:CON|PRN|AUX|NUL|CLOCK\$|CONIN\$|CONOUT\$|(?:COM|LPT)[0-9\u00b9\u00b2\u00b3])$", re.I)


def clean_text(value, limit=300):
    """Texto de una sola línea y sin caracteres de control ni marcas invisibles, para enseñarlo o guardarlo."""
    text = _INVISIBLE.sub("", str(value or ""))
    text = "".join(" " if unicodedata.category(c) in ("Cc", "Zl", "Zp") else c for c in text)
    text = "".join(c for c in text if unicodedata.category(c) not in ("Cs", "Cn"))
    return re.sub(r"\s+", " ", text).strip()[:limit]


def safe_name(title, fallback="Audio", limit=100):
    """Nombre de archivo que vale en Windows y en Linux. Conserva tildes y otros alfabetos; quita emojis (muchos
    programas no los escriben) y cambia los signos prohibidos por algo que se lea bien."""
    text = unicodedata.normalize("NFC", clean_text(title, 1000))
    text = re.sub(r"\s*[:\u2236\ua789]\s+", " - ", text)
    text = re.sub(r"[\\/|:]+", "-", text)
    text = re.sub(r"[<>\"?*]+", "", text)
    text = "".join(c for c in text if unicodedata.category(c) not in ("So", "Sk", "Cf", "Co", "Me")
                   and not 0xFE00 <= ord(c) <= 0xFE0F)
    text = re.sub(r"\s+", " ", text).strip(" .-~")
    text = _shorten(text, limit).rstrip(" .")
    if not re.search(r"\w", text):
        return safe_name(fallback, "Audio", limit) if fallback != "Audio" else "Audio"
    if _RESERVED.match(text.split(".")[0].strip()):
        text = "_" + text  # CON, NUL, COM1... son aparatos en Windows, no archivos
    return text


def _shorten(text, limit):
    """Recorta sin partir una letra: Windows cuenta en UTF-16 y Linux en bytes (255 como mucho)."""
    while len(text.encode("utf-16-le")) // 2 > limit or len(text.encode("utf-8")) > 200:
        text = text[:-1]
    return text


def _publish(folder, base, sources, label=None):
    """Lleva esos archivos a la carpeta con el primer nombre que esté libre para todos: "Tema", "Tema (2)"... Nunca pisa
    nada, ni siquiera si otro programa crea el mismo nombre a la vez, y nunca deja archivos vacíos ni a medias.
    sources: {final: dónde está ahora}, en el orden en que se quieren colocar. label(rutas): lo que haya que escribir
    antes con los nombres ya elegidos. Devuelve {final: ruta}."""
    for n in range(1, 10000):
        name = base if n == 1 else "%s (%d)" % (base, n)
        targets = {ending: os.path.join(folder, name + ending) for ending in sources}
        if any(os.path.lexists(path) for path in targets.values()):
            continue
        placed = []
        try:
            if label:
                label(targets)
            for ending, source in sources.items():
                _move(source, targets[ending])
                placed.append(ending)
            return targets
        except OSError as e:
            for ending in placed:
                _move(targets[ending], sources[ending], over=True)
            if not isinstance(e, FileExistsError):  # si existe es que alguien lo acaba de coger: se prueba el siguiente
                raise LinkError("cannot_write", e) from e
    raise LinkError("cannot_write", "sin nombres libres")


def _move(source, target, over=False):
    """Cambia de sitio sin copiar (es el mismo disco). over=False: si el nombre ya existe, FileExistsError. Se insiste un
    poco: el antivirus de Windows suele tener abierto un archivo recién escrito."""
    for wait in (0.05, 0.1, 0.2, 0.4, 0.8, 1.5, 3.0, None):
        try:
            return os.replace(source, target) if over else _move_new(source, target)
        except PermissionError:
            if wait is None:
                raise
            time.sleep(wait)


def _move_new(source, target):
    if os.name == "nt":
        return os.rename(source, target)  # aquí Windows ya se niega a pisar; en los demás, os.rename pisa sin avisar
    try:
        os.link(source, target)
    except FileExistsError:
        raise
    except OSError:  # un disco sin enlaces duros (memorias USB, algunas redes): se ocupa el nombre y se cambia de golpe
        with open(target, "xb"):
            pass
        return os.replace(source, target)
    os.remove(source)


def _remove(*paths):
    """Borra lo que ha creado este módulo. En Windows un archivo recién cerrado puede seguir ocupado un instante."""
    for path in paths:
        for wait in (0, 0.05, 0.1, 0.2, 0.4, 0.8):
            time.sleep(wait)
            try:
                if os.path.isdir(path) and not os.path.islink(path):
                    shutil.rmtree(path)
                elif os.path.lexists(path):
                    os.remove(path)
                break
            except OSError:
                continue


def _now():
    return datetime.datetime.now().astimezone().isoformat(timespec="seconds")


# ---------------------------------------------------------------- proceso aparte

def run_child(op, request, on_event=None, cancel=None, cleanup=(), stall_seconds=240):
    """Ejecuta una tarea de links_child.py y devuelve su resultado. on_event recibe cada aviso. Si cancel() dice
    que sí, el proceso se para en seco. cleanup: carpetas que el hijo debe borrar si el trabajador desaparece. Si pasa de
    MAX_MEMORY_MB (o del max_memory_mb de la petición) se para solo."""
    script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "links_child.py")
    # Sin PYTHON* ni YTDLP_*: nada del equipo cambia cómo se comporta la herramienta.
    env = {k: v for k, v in os.environ.items()
           if not k.upper().startswith(("PYTHON", "YTDLP_", "DENO_")) and k.upper() != "SSLKEYLOGFILE"}
    extra = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {"start_new_session": True}
    try:
        proc = subprocess.Popen([sys.executable, "-I", script], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE, env=env, **extra)
    except OSError as e:
        raise LinkError("crash", e) from e
    lines, noise = queue.Queue(), []

    def read_events():
        for line in proc.stdout:
            lines.put(line)
        lines.put(None)

    def read_noise():
        for line in proc.stderr:
            noise.append(line.decode("utf-8", "replace"))
            del noise[:-40]

    readers = [threading.Thread(target=f, daemon=True) for f in (read_events, read_noise)]
    for t in readers:
        t.start()
    try:
        # La tubería de entrada se queda abierta a propósito: si el trabajador muere, el hijo lo nota y se cierra.
        payload = dict({"max_memory_mb": MAX_MEMORY_MB}, **request, op=op, cleanup=list(cleanup))
        proc.stdin.write(json.dumps(payload).encode("ascii") + b"\n")
        proc.stdin.flush()
        last = told = time.monotonic()
        while True:
            if cancel and cancel():
                raise LinkError("cancelled")
            try:
                line = lines.get(timeout=0.1)
            except queue.Empty:
                now = time.monotonic()
                if now - last > stall_seconds:
                    raise LinkError("timeout", "sin noticias en %d s" % stall_seconds) from None
                if on_event and now - max(last, told) > QUIET_SECONDS:
                    told = now
                    on_event("waiting", {"idle": round(now - last)})
                continue
            if line is None:
                raise LinkError("crash", "".join(noise))
            last = time.monotonic()
            event = json.loads(line)
            kind = event.pop("t")
            if kind == "result":
                return event
            if kind == "error":
                raise LinkError(event["code"], event.get("detail", ""), **event.get("fields", {}))
            if on_event:
                on_event(kind, event)
    except (BrokenPipeError, json.JSONDecodeError) as e:
        raise LinkError("crash", "%s\n%s" % (e, "".join(noise))) from e
    finally:
        _stop(proc)
        for t in readers:
            t.join(timeout=1)
        for pipe in (proc.stdin, proc.stdout, proc.stderr):
            try:
                pipe.close()
            except OSError:
                pass


def _stop(proc):
    """Para el proceso y lo que haya lanzado (el motor de JavaScript). Si ya había terminado, no hace nada."""
    try:
        proc.wait(timeout=0.02)
        return
    except subprocess.TimeoutExpired:
        pass
    try:
        if os.name == "nt":
            proc.kill()  # el python.exe del entorno es un lanzador: Windows cierra con él al Python de verdad
        else:
            os.killpg(proc.pid, 9)
    except OSError:
        pass
    try:
        proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        pass


def _in_temp(op, request, cancel=None):
    """Una tarea que no deja archivos: trabaja en una carpeta temporal que se borra siempre, también al cancelar."""
    work = tempfile.mkdtemp(prefix="surge-")
    try:
        return run_child(op, dict(request, work=work), cancel=cancel, cleanup=[work])
    finally:
        _remove(work)


def selftest(cancel=None):
    """Prueba sin internet de que el motor de JavaScript y yt-dlp se entienden: {"ok", "checked", "ms", "detail"}.
    checked=False: yt-dlp ha cambiado por dentro y no se ha podido comprobar, aunque no se ha visto nada malo."""
    try:
        return _in_temp("selftest", {}, cancel)
    except LinkError as e:
        if e.code == "cancelled":
            raise
        return {"ok": False, "checked": True, "ms": 0, "detail": "%s\n%s" % (e.code, e.detail)}


# ---------------------------------------------------------------- información

def info(link, cancel=None, limit=MAX_LIST):
    """Datos del vídeo (kind="video") o de la lista (kind="playlist", con items para elegir). Lanza LinkError con el
    motivo si no se puede: privado, borrado, de pago, por edad, directo..."""
    parsed = parse_one(link)
    # La mitad de memoria que al bajar: aquí solo se leen páginas, y puede haber tres mirándose a la vez.
    out = _in_temp("info", {"url": parsed["url"], "limit": min(max(1, int(limit)), MAX_LIST),
                            "max_memory_mb": MAX_MEMORY_MB / 2}, cancel)
    out["site"] = parsed["site"]
    if parsed["playlist"] and out.get("kind") == "video":
        out["playlist"] = parsed["playlist"]
    return out


# ---------------------------------------------------------------- descarga

class _Lock:
    """Cerrojo del sistema sobre la carpeta de trabajo: dos ventanas no pueden bajar lo mismo a la vez. Si el
    programa se cierra de golpe, el sistema lo suelta solo."""

    def __init__(self, path):
        self.path, self.file = path, None

    def acquire(self):
        self.file = open(self.path, "a+b")
        try:
            if os.name == "nt":
                import msvcrt

                self.file.seek(0)
                msvcrt.locking(self.file.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl

                fcntl.flock(self.file, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return True
        except OSError:
            self.release()
            return False

    def real(self):
        """False si el archivo que se ha cerrado ya no es el que hay en la carpeta: otra ventana lo ha borrado justo
        antes, y una tercera podría estar usando uno nuevo."""
        try:
            return os.path.samestat(os.fstat(self.file.fileno()), os.stat(self.path))
        except OSError:
            return False

    def release(self):
        if self.file:
            self.file.close()
            self.file = None


def _claim(folder, key):
    """Carpeta de trabajo de ese enlace y su cerrojo, ya cogido. Si otra ventana la está borrando en ese instante
    (acaba de terminar con el mismo enlace o está quitando restos), se vuelve a crear. Si pasado casi un segundo sigue
    cogida, es que se está usando de verdad."""
    if len(folder) > MAX_FOLDER and os.name == "nt":
        raise LinkError("path_too_long")
    work = os.path.join(folder, WORK_PREFIX + hashlib.sha256(key.encode()).hexdigest()[:16])
    for wait in [0.02] * 40 + [None]:
        try:
            os.makedirs(work, exist_ok=True)
            lock = _Lock(os.path.join(work, LOCK))
            if lock.acquire():
                if lock.real():
                    _hide(work)
                    return work, lock
                lock.release()
        except (FileNotFoundError, PermissionError) as e:  # Windows dice «acceso denegado» mientras se está borrando
            if wait is None:
                raise LinkError("cannot_write", e) from e
        except OSError as e:
            raise LinkError("cannot_write", e) from e
        time.sleep(wait or 0)
    raise LinkError("busy")


def _hide(folder):
    """En Windows, una carpeta que empieza por punto se ve como las demás: hay que marcarla como oculta."""
    if os.name == "nt":
        import ctypes

        ctypes.WinDLL("kernel32").SetFileAttributesW(folder, 2)  # FILE_ATTRIBUTE_HIDDEN


def _discard(work, lock):
    """Borra la carpeta de trabajo. El cerrojo se suelta lo último: si no, otra ventana podría empezar a usarla a medio
    borrar."""
    for name in _names(work):
        if name != LOCK:
            _remove(os.path.join(work, name))
    if os.name == "nt":
        lock.release()  # Windows no deja borrar un archivo abierto; si otra ventana lo coge ahora, tampoco: se queda
    _remove(lock.path)
    try:
        os.rmdir(work)
    except OSError:
        pass
    lock.release()


def _sweep(work):
    """Borra una carpeta de trabajo que se ha quedado sola, salvo que otra ventana ya la esté usando. Devuelve lo que
    ocupaba."""
    lock = _Lock(os.path.join(work, LOCK))
    try:
        if os.path.islink(work) or not os.path.isdir(work) or not lock.acquire():
            return 0
    except OSError:
        return 0  # la acaba de borrar otra ventana
    size = _bytes(work, _names(work))
    _discard(work, lock)
    return size


def _names(folder):
    try:
        return os.listdir(folder)
    except OSError:
        return []


def _bytes(folder, names):
    total = 0
    for name in names:
        try:
            total += os.path.getsize(os.path.join(folder, name))
        except OSError:
            pass
    return total


def _partial_bytes(work):
    """Lo que hay bajado de ese enlace y se puede aprovechar otro día. Sin estado.json no se sabe de qué versión del
    archivo es: no sirve."""
    names = _names(work)
    if "estado.json" not in names:
        return 0
    return _bytes(work, [n for n in names if n.startswith("audio.") and not n.endswith(".ytdl")])


def clean_partials(folder, older_than_days=0):
    """Borra lo que quedó a medias en esa carpeta (más viejo que tantos días). Devuelve los MB liberados. Lo que no se
    puede aprovechar, porque el programa se cerró de golpe, se va sea de cuando sea. No toca lo que se esté bajando."""
    freed = 0
    for name in _names(folder):
        work = os.path.join(folder, name)
        if name.startswith(WORK_PREFIX) and (_age(work) >= older_than_days * 86400 or not _partial_bytes(work)):
            freed += _sweep(work)
    return round(freed / 1e6, 2)


def _age(path):
    try:
        return max(0.0, time.time() - os.path.getmtime(path))
    except OSError:
        return 0


def find_downloaded(folder, key):
    """La ficha de una descarga anterior del mismo vídeo en esa carpeta, si el original sigue ahí entero."""
    for name in _names(folder):
        path = os.path.join(folder, name)
        try:
            if not name.lower().endswith(".json") or os.path.getsize(path) > 65536:
                continue
            with open(path, encoding="utf-8") as f:
                card = json.load(f)
            files = {k: os.path.join(folder, os.path.basename(v)) for k, v in card["files"].items()}
            if card["source"]["key"] == key and os.path.getsize(files["original"]) == card["original"]["bytes"]:
                files = {k: p for k, p in files.items() if os.path.isfile(p) and os.path.getsize(p)}
                return {"card": card, "files": files, "sidecar": path}
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            continue
    return None


# Tras estos fallos lo bajado se guarda para seguir otro día. Cualquier otro (cancelar, privado...) lo borra.
_KEEP = ("network", "timeout", "server", "dns", "crash", "forbidden", "blocked")


def download(link, folder, progress=None, cancel=None, limits=None, rights=None, wav=False, force=False, title=""):
    """Baja el mejor audio disponible a esa carpeta, sin pisar nada, y deja al lado una ficha .json con de dónde
    salió y la declaración de derechos. wav=True lo pasa además a WAV de 32 bits flotante.

    progress(estado, datos): "info" (título, canal, duración), "downloading" y "decoding" (value, mb, speed, eta) y
    "waiting" (idle: segundos que lleva la web sin contestar; se sigue intentando).
    cancel(): se consulta diez veces por segundo; si dice que sí, se para y no queda ningún resto.
    limits: {"max_minutes", "max_mb"}. Si se corta la conexión, la siguiente llamada sigue por donde iba.
    title: con qué nombre se guarda; vacío, el que diga la web. force: bajarlo otra vez aunque ya esté. Si ya estaba y no
    se fuerza, no se toca la web, pero la declaración de ahora queda apuntada en la ficha.
    Devuelve los datos del vídeo y las rutas: original, path (el WAV) y sidecar (la ficha)."""
    declared = check_rights(rights)
    parsed = parse_one(link)
    limits = check_limits(limits)
    notify = progress or (lambda state, data: None)
    folder = os.path.abspath(folder)
    work, lock = _claim(folder, parsed["key"])
    before, keep = _partial_bytes(work), False
    try:
        found = None if force else find_downloaded(folder, parsed["key"])
        if found:
            return _again(found, folder, work, declared, limits, notify, cancel, wav)
        got = run_child("download", dict(limits, url=parsed["url"], work=work, wav=wav), notify, cancel, [work])
        got["info"]["title"] = clean_text(title) or got["info"]["title"]
        audio = _decode(got["file"], work, limits, notify, cancel) if wav else None
        return _place(folder, work, parsed, declared, got, audio)
    except LinkError as e:
        # Si no se sabe qué ha pasado, lo bajado se guarda solo si ha llegado algo más: si no, puede ser lo que estorba.
        keep = e.code in _KEEP or (e.code == "unknown" and _partial_bytes(work) > before)
        raise
    finally:
        if keep and _partial_bytes(work):
            _remove(os.path.join(work, WAV))  # si ha reventado al convertir, ese trozo no sirve y puede ocupar gigas
            lock.release()
        else:
            _discard(work, lock)


def check_limits(limits):
    """Topes pedidos, o los normales si faltan o no tienen sentido."""
    out = dict(DEFAULT_LIMITS)
    for key in out:
        value = (limits or {}).get(key)
        if isinstance(value, (int, float)) and not isinstance(value, bool) and 0 < value < 1e6:
            out[key] = value
    return out


def convert(source, out, sample_rate=0, max_minutes=0, progress=None, cancel=None):
    """Un archivo cualquiera de audio o vídeo del equipo, a WAV de 32 bits flotante. Si el nombre ya existe, se guarda
    como "nombre (2).wav". Devuelve los datos del original y del WAV."""
    folder, name = os.path.split(os.path.abspath(out))
    clean_partials(folder, KEEP_PARTIAL_DAYS)  # lo que dejara otra vez que se cerró todo de golpe
    work, lock = _claim(folder, uuid.uuid4().hex)
    try:
        got = _decode(os.path.abspath(source), work, {"max_minutes": max_minutes}, progress, cancel, sample_rate, probe=True)
        return dict(got, path=_publish(folder, os.path.splitext(name)[0], {".wav": got["path"]})[".wav"])
    finally:
        _discard(work, lock)


def _decode(source, work, limits, notify, cancel, sample_rate=0, probe=False):
    return run_child("decode", {"in": source, "out": os.path.join(work, WAV), "sample_rate": sample_rate, "probe": probe,
                                "max_seconds": limits["max_minutes"] * 60}, notify, cancel, [work])


def _again(found, folder, work, declared, limits, notify, cancel, wav):
    """Ya estaba bajado: no se vuelve a la web. Si falta el WAV (ocupa mucho y es normal borrarlo), sale otra vez del
    original."""
    card, files, changed = found["card"], found["files"], _declare(found["card"], declared)
    if wav and "wav" not in files:
        audio = _decode(files["original"], work, limits, notify, cancel)
        base = os.path.splitext(os.path.basename(found["sidecar"]))[0]
        files["wav"] = _publish(folder, base, {".wav": audio["path"]})[".wav"]
        _note_wav(card, files["wav"], audio)
        changed = True
    if changed:
        try:
            _write_json(found["sidecar"], card, work)
        except OSError as e:
            raise LinkError("cannot_write", e) from e
    return _from_card(found)


def _declare(card, declared):
    """Apunta la declaración de derechos de ahora. Si es otra que la que había, la de antes se guarda en el historial. False
    si no hay nada que cambiar."""
    before = card.get("rights") or {}
    if {k: v for k, v in before.items() if k != "declared_at"} == {k: v for k, v in declared.items() if k != "declared_at"}:
        return False
    card["rights_history"] = ((card.get("rights_history") or []) + ([before] if before else []))[-20:]
    card["rights"] = declared
    return True


# Con qué terminación se guarda cada tipo de archivo, según lo que lleva dentro; la primera es la normal. La que diga la
# web solo se respeta si está aquí: así un audio que se llame «lista.asx» no se guarda como algo que abre otras cosas.
_ENDINGS = {"mov": (".m4a", ".mp4", ".mov", ".m4v", ".m4b", ".3gp", ".3g2"), "matroska": (".mka", ".webm", ".mkv", ".weba"),
            "ogg": (".ogg", ".opus", ".oga", ".ogv"), "asf": (".wma", ".wmv", ".asf"), "mpegts": (".ts",),
            "mpeg": (".mpg", ".mpeg"), "aiff": (".aiff", ".aif"), "rm": (".rm", ".ra"), "eac3": (".eac3", ".ec3"),
            "mpc8": (".mpc",), "loas": (".loas", ".latm")}
_ENDINGS.update({k: ("." + k,) for k in ("aac", "ac3", "amr", "ape", "au", "avi", "caf", "dts", "flac", "flv", "mp3", "mpc",
                                         "tta", "w64", "wav", "wv")})


def _ending(container, source):
    """Lo que llega por trozos (HLS) viene en otro envoltorio aunque la web lo llame .mp4: con su nombre de verdad se abre
    en cualquier programa. Sin PyAV no se sabe qué lleva dentro (container vacío) y vale cualquiera de la lista."""
    said = os.path.splitext(source)[1].lower()
    known = _ENDINGS.get(container) or [".audio"] + [e for endings in _ENDINGS.values() for e in endings]
    return said if said in known else known[0]


def _place(folder, work, parsed, declared, got, audio):
    """Pone los archivos en su sitio con un nombre libre. La ficha va la primera: si se va la luz justo entonces, nunca
    queda un audio sin saber de dónde salió."""
    data, original = got["info"], " (original)" + _ending(got["container"], got["file"])
    real = audio["seconds"] if audio else None if got.get("estimated") else got["seconds"]
    data["warnings"] = data["warnings"] + _length_doubt(data["seconds"], real)
    base = safe_name(data["title"], "Audio de " + data["site"])
    if os.name == "nt":
        base = safe_name(base, "Audio", max(20, min(100, 240 - len(folder) - len(original) - len(" (100)"))))
    label, card = os.path.join(work, "ficha.json"), {}

    def name_card(paths):
        card.update(_card(parsed, declared, got, audio, paths[original], paths.get(".wav")))
        _write_json(label, card, work)

    sources = {".json": label, original: got["file"]}
    if audio:
        sources[".wav"] = audio["path"]
    paths = _publish(folder, base, sources, name_card)
    files = {"original": paths[original]}
    if audio:
        files["wav"] = paths[".wav"]
    return dict(data, **dict(_from_card({"card": card, "files": files, "sidecar": paths[".json"]}), already=False))


def _length_doubt(said, real):
    """La web dice una duración y sale otra: puede ser un corte del que no avisan ni la web ni el archivo."""
    if not said or not real or abs(real - said) <= max(3, said * 0.05):
        return []
    return ["La web dice que dura %s y han salido %s. Escúchalo antes de usarlo: puede que falte o sobre un trozo."
            % (_clock(said), _clock(real))]


def _clock(seconds):
    minutes, seconds = divmod(round(seconds), 60)
    return "%d:%02d:%02d" % (*divmod(minutes, 60), seconds) if minutes >= 60 else "%d:%02d" % (minutes, seconds)


def _card(parsed, declared, got, audio, original, wav):
    data = got["info"]
    card = {
        "app": "SURGE STUDIO AI", "schema": 1,
        "source": {"url": parsed["url"], "key": parsed["key"]},
        "downloaded_at": _now(), "rights": declared,
        "files": {"original": os.path.basename(original)},
        "original": {k: got[k] for k in ("bytes", "sha256", "codec", "sample_rate", "channels", "seconds", "format_id")},
        "tool": got["tool"], "warnings": data["warnings"],
    }
    card["source"].update({k: data[k] for k in ("site", "id", "title", "channel", "channel_url", "seconds",
                                                "uploaded", "license")})
    if audio:
        _note_wav(card, wav, audio)
    return card


def _note_wav(card, path, audio):
    card["files"]["wav"] = os.path.basename(path)
    card["wav"] = dict({k: audio[k] for k in ("sample_rate", "channels", "frames", "seconds", "peak")}, format="float32")
    card["warnings"] = list(dict.fromkeys((card.get("warnings") or []) + audio["warnings"]))


def _write_json(path, card, work):
    """Se escribe aparte, en la carpeta de trabajo, y se cambia de golpe: nunca queda una ficha a medias."""
    tmp = os.path.join(work, "ficha.tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(card, f, ensure_ascii=False, indent=2)
    _move(tmp, path, over=True)


def _from_card(found):
    """Lo que se cuenta de un audio que está en la carpeta. Sale igual recién bajado que un mes después."""
    card, files = found["card"], found["files"]
    source, original, sound = card["source"], card["original"], card.get("wav") or card["original"]
    is_open = is_open_license(source.get("license") or "")
    warnings = list(card.get("warnings") or [])
    if (card.get("rights") or {}).get("basis") == "open_license" and not is_open:
        warnings.append("La web no dice que este vídeo tenga una licencia abierta. Compruébalo antes de usarlo.")
    out = {k: source.get(k, "") for k in ("site", "id", "title", "channel", "channel_url", "uploaded", "license")}
    out.update(kind="video", url=source["url"], seconds=sound.get("seconds") or source.get("seconds"), open_license=is_open,
               original=files["original"], sidecar=found["sidecar"], already=True, warnings=warnings,
               mb=round(original["bytes"] / 1e6, 2), codec=original["codec"],
               sample_rate=sound["sample_rate"], channels=sound["channels"])
    if "wav" in files:
        out.update(path=files["wav"], peak=sound.get("peak"))
    return out


def is_open_license(text):
    """True si la licencia que declara la web deja reutilizar. Sin declaración, o con la normal, es que no."""
    return bool(re.search(r"creative ?commons|reuse allowed|public domain|dominio público|no-rights-reserved|\bcc0\b|"
                          r"^cc[ -]by\b|^by(?:-(?:nc|nd|sa))*$", text, re.I))  # las dos últimas: SoundCloud y Vimeo


def license_limits(text):
    """Lo que una licencia abierta sigue sin permitir, para que no se pase por alto."""
    out = []
    if re.search(r"\bnc\b|non-?commercial", text, re.I):
        out.append("Su licencia no permite el uso comercial.")
    if re.search(r"\bnd\b|no-?deriv", text, re.I):
        out.append("Su licencia no permite modificarlo ni hacer obras nuevas con él.")
    return out
