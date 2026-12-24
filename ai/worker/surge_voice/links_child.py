"""Proceso aparte de links.py: aquí dentro es donde yt-dlp habla con la web y donde se abren los archivos bajados.

Lo arranca links.run_child con `python -I links_child.py`. Lee una petición JSON por la entrada estándar, cuenta lo
que va pasando con una línea JSON por aviso y termina. Tres precauciones:

- La entrada se queda abierta mientras viva el trabajador. Si se cierra (la app lo ha parado), este proceso borra lo
  que estaba bajando y se va: nunca queda una descarga suelta gastando red.
- Un guardián (sys.addaudithook, que no se puede quitar una vez puesto) no deja lanzar ningún programa salvo el motor
  de JavaScript de este entorno, ni conectar con el propio equipo o la red de casa, ni siquiera a través de una
  redirección o de un nombre de internet que apunte a una dirección privada.
- Un tope de memoria. Una página de 1 MB comprimida puede ocupar gigas al abrirla, y yt-dlp las lee enteras: antes de que
  el ordenador se quede sin memoria, este proceso se para y dice por qué."""
import hashlib
import json
import os
import re
import socket
import subprocess
import sys
import sysconfig
import tempfile
import threading
import time
import traceback
import urllib.parse
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from surge_voice.links import (MAX_LIST, MAX_MEMORY_MB, _as_address, _remove, _sweep, clean_text, host_problem,  # noqa: E402
                               is_open_license, is_public, license_limits, parse_one)
from surge_voice.links_errors import LinkError, check_room, explain, time_text  # noqa: E402

STOP = threading.Event()  # el trabajador ha desaparecido
_out = None
_out_lock = threading.Lock()


def send(what, /, **data):
    line = json.dumps(dict(data, t=what)).encode("ascii") + b"\n"
    with _out_lock:
        _out.write(line)
        _out.flush()


# ---------------------------------------------------------------- guardián

class Guard:
    _PROGRAMS = {"os.system", "os.exec", "os.spawn", "os.startfile", "os.startfile/2", "pty.spawn", "os.fork",
                 "os.forkpty"}

    def __init__(self, engine):
        self.engine = engine
        self.blocked = None  # el motivo del último bloqueo de red, para explicárselo a la persona
        self.proxies = _proxy_addresses()

    def __call__(self, event, args):
        if event == "socket.connect":
            self._connect(args[1])
        elif event == "urllib.Request":
            self._url(args[0])
        elif event in ("subprocess.Popen", "os.posix_spawn", "_winapi.CreateProcess"):
            self._program(args[0], args[1])
        elif event in self._PROGRAMS:
            raise PermissionError("programa no permitido")
        elif event == "socket.sendto":
            self._connect(args[1])

    def _connect(self, address):
        host = address[0] if isinstance(address, tuple) else ""
        if isinstance(address, tuple) and (host, address[1]) in self.proxies:
            return
        ip = _as_address(host)
        if ip is not None and (is_public(ip) or host_problem(host) is None):
            return
        self._stop("local_address", host)

    def _url(self, url):
        parts = urllib.parse.urlsplit(url)
        problem = "scheme" if parts.scheme.lower() not in ("http", "https") else host_problem(parts.hostname)
        if problem:
            self._stop(problem, url)

    def _stop(self, code, what):
        self.blocked = LinkError(code, "bloqueado: %s" % what)
        raise PermissionError("dirección no permitida")

    def _program(self, executable, args):
        if self.engine:
            if isinstance(args, str):  # en Windows la orden llega como un solo texto
                first = subprocess.list2cmdline([self.engine])
                if args == first or args.startswith(first + " "):
                    return
            else:
                program = executable or (args[0] if args else "")
                if os.path.normcase(os.fspath(program)) == os.path.normcase(self.engine):
                    return
        raise PermissionError("programa no permitido")


def _proxy_addresses():
    """Si el equipo sale a internet por un proxy, hay que poder conectar con él aunque esté en la red local."""
    found = set()
    for scheme, url in urllib.request.getproxies().items():
        if scheme == "no":
            continue
        parts = urllib.parse.urlsplit(url if "://" in url else "http://" + url)
        try:
            for *_, address in socket.getaddrinfo(parts.hostname, parts.port or 80, type=socket.SOCK_STREAM):
                found.add((address[0], address[1]))
        except (OSError, ValueError, TypeError):
            continue
    return found


def js_engine():
    """El motor de JavaScript instalado con pip en este mismo entorno. No se busca en ningún otro sitio."""
    path = os.path.join(sysconfig.get_path("scripts"), "deno.exe" if os.name == "nt" else "deno")
    return path if os.path.isfile(path) else None


GUARD = Guard(js_engine())


# ---------------------------------------------------------------- yt-dlp

class Log:
    """Lo que cuenta yt-dlp no se enseña, pero los avisos se guardan: a menudo explican el fallo."""

    def __init__(self):
        self.warnings = []

    def debug(self, message):
        pass

    info = debug

    def warning(self, message):
        self.warnings.append(clean_text(message, 400))
        del self.warnings[:-20]

    error = warning


# Los clientes de YouTube que yt-dlp usa para dar un rodeo cuando un vídeo tiene aviso de edad o pide iniciar sesión.
# Excluidos, no los pide nunca, ni siquiera por su cuenta: ese vídeo acaba en un mensaje claro.
EXCLUDED_CLIENTS = ["web_embedded", "web_creator"]


def open_ydl(log, hook=None):
    """yt-dlp preparado para este trabajo: solo lo que se dice aquí, nada de lo que haya configurado en el equipo."""
    os.environ["YTDLP_NO_PLUGINS"] = "1"  # se mira al cargar el paquete
    os.environ.update(DENO_DIR=os.path.join(os.getcwd(), "deno"), DENO_NO_UPDATE_CHECK="1", DENO_NO_PROMPT="1",
                      NO_COLOR="1")
    try:
        import yt_dlp
        from yt_dlp.networking import _helper
        from yt_dlp.networking._urllib import UrllibRH
    except ImportError as e:
        raise LinkError("tool_missing", e, name="yt-dlp") from e
    _trust_both_stores(_helper)

    class Downloader(yt_dlp.YoutubeDL):
        pieces = False    # True si el audio viene por trozos (HLS o DASH)
        resuming = False  # True si ya hay un trozo de antes y se pide el resto
        file_mark = ""    # qué versión del archivo está dando la web: su ETag o, si no hay, su fecha
        _surge_director = None

        # Siempre el mismo motor de red, haya lo que haya instalado: el guardián ve pasar todas sus direcciones.
        @property
        def _request_director(self):
            if self._surge_director is None:
                self._surge_director = self.build_request_director([UrllibRH])
            return self._surge_director

        def urlopen(self, req):
            headers = getattr(req, "headers", {})
            asked = headers.get("Range") or ""
            # El resto de un archivo, solo si no ha cambiado; si ha cambiado, la web lo manda entero. «bytes=N-» es siempre
            # un resto, también en los reintentos que yt-dlp hace por su cuenta. Un tramo cerrado puede ser uno más de los que
            # pide YouTube: ese lleva la marca solo al continuar algo cortado.
            if asked and self.file_mark and (self.resuming or asked.endswith("-")):
                headers["If-Range"] = self.file_mark
            response = super().urlopen(req)
            tag = response.headers.get("ETag") or ""
            self.file_mark = tag if tag.startswith('"') else response.headers.get("Last-Modified") or ""
            if self.pieces and response.status != 206 and re.fullmatch(r"bytes=\d+-\d+", asked):
                # Cada trozo es un tramo del mismo archivo y la web lo manda entero: saldría la canción repetida tantas
                # veces como trozos.
                raise LinkError("format", "la web no sabe dar tramos")
            return response

    engine = js_engine()
    return Downloader({
        "logger": log, "quiet": True, "noprogress": True, "color": "never", "cachedir": False,
        "js_runtimes": {"deno": {"path": engine}} if engine else {}, "remote_components": [],
        "extractor_args": {"youtube": {"player_client": ["default"] + ["-" + c for c in EXCLUDED_CLIENTS]}},
        "geo_bypass": False, "allow_unplayable_formats": False, "usenetrc": False, "enable_file_urls": False,
        "noplaylist": True, "extract_flat": "in_playlist",
        "format": choose_format, "outtmpl": {"default": "audio.%(format_id).20s.%(ext)s"}, "windowsfilenames": True,
        "socket_timeout": 20, "retries": 4, "fragment_retries": 4, "extractor_retries": 2, "file_access_retries": 5,
        "retry_sleep_functions": {k: (lambda n: min(4.0, 0.5 * 2 ** n)) for k in ("http", "fragment", "extractor")},
        "skip_unavailable_fragments": False,  # mejor un fallo claro que un audio con huecos
        "continuedl": True, "updatetime": False, "fixup": "never", "postprocessors": [],
        "external_downloader": {"default": "native"},
        "progress_hooks": [hook] if hook else [],
    })


def _trust_both_stores(helper):
    """Certificados del sistema y de Mozilla (certifi) a la vez. En un Windows recién instalado faltan algunos en su
    almacén; y si el antivirus revisa el tráfico, el suyo solo está ahí. Uno solo de los dos fallaría a veces."""
    system = getattr(helper, "ssl_load_certs", None)
    if system is None:
        return  # una versión futura de yt-dlp puede cambiarlo por dentro: se queda con lo que traiga

    def both(context, use_certifi=True):
        system(context, use_certifi=False)
        try:
            import certifi

            context.load_verify_locations(cafile=certifi.where())
        except (ImportError, OSError):
            pass

    helper.ssl_load_certs = both


_PROTOCOLS = {"http", "https", "m3u8", "m3u8_native", "http_dash_segments"}


def choose_format(ctx):
    """El mejor audio sin vídeo. Si la web solo da vídeo con sonido, el que lleve el mejor sonido y pese menos."""
    usable = [f for f in ctx["formats"] if (f.get("protocol") or "https") in _PROTOCOLS and f.get("acodec") != "none"]
    # Primero el idioma original: YouTube ofrece doblajes automáticos y a veces suenan "mejor" sobre el papel.
    first = max((_language(f) for f in usable), default=0)
    usable = [f for f in usable if _language(f) == first]
    alone = [f for f in usable if f.get("vcodec") == "none"]
    if alone:
        yield alone[-1]  # yt-dlp los ordena de peor a mejor
        return
    rated = [f for f in usable if f.get("abr")]
    if rated:
        best = max(f["abr"] for f in rated)
        yield min((f for f in rated if f["abr"] >= best - 1), key=_weight)
    elif usable:
        # La web no dice cómo es el sonido: hasta 720p suele ir completo y no obliga a bajar gigas de imagen.
        yield ([f for f in usable if (f.get("height") or 0) <= 720] or usable[:1])[-1]


def _language(f):
    return -1 if f.get("language_preference") is None else f["language_preference"]


def _weight(f):
    return f.get("filesize") or f.get("filesize_approx") or (f.get("tbr") or f.get("height") or 0) * 1e6


def extract(ydl, log, url):
    try:
        return ydl.extract_info(url, download=False)
    except Exception as e:
        raise translate(e, log, url) from e


def translate(error, log, url):
    """De cualquier fallo de yt-dlp a un LinkError con su motivo."""
    if GUARD.blocked:
        return GUARD.blocked
    if isinstance(error, LinkError):
        return error
    youtube = "youtube.com/" in url or "youtu.be/" in url
    code = explain(error, youtube=youtube, js=js_engine() is not None, warnings=log.warnings)
    return LinkError(code, "\n".join([str(error)] + log.warnings[-5:]))


# ---------------------------------------------------------------- datos del vídeo

def is_list(info):
    return info.get("_type") in ("playlist", "multi_video")


def single(ydl, log, info):
    """El vídeo de una página. Una lista de un solo elemento vale; con varios hay que elegir antes."""
    for _ in range(3):
        if not is_list(info):
            return info
        entries = [e for e in info.get("entries") or [] if e]
        if not entries:
            raise LinkError("empty_playlist")
        if len(entries) > 1:
            raise LinkError("playlist")
        info = extract(ydl, log, entry_url(entries[0], info))
    raise LinkError("playlist")


def check_allowed(info):
    """Lo que la herramienta sabría bajar pero este estudio no quiere: directos, socios, pago, edad..."""
    status = info.get("live_status")
    if info.get("is_live") or status == "is_live":
        raise LinkError("live")
    if status == "is_upcoming":
        raise LinkError("upcoming")
    if status == "post_live":
        raise LinkError("post_live")
    code = {"private": "private", "premium_only": "paid", "subscriber_only": "members",
            "needs_auth": "login"}.get(info.get("availability"))
    if code:
        raise LinkError(code)
    if (info.get("age_limit") or 0) >= 18:
        raise LinkError("age")


def describe(info, url):
    license_text = clean_text(info.get("license"))
    size = info.get("filesize") or info.get("filesize_approx")
    day = str(info.get("upload_date") or "")
    host = urllib.parse.urlsplit(info.get("webpage_url") or url).hostname or ""
    seconds = info.get("duration")
    return {
        "kind": "video", "id": clean_text(info.get("id"), 200), "url": url,
        "site": "YouTube" if info.get("extractor_key") == "Youtube" else host.removeprefix("www."),
        "title": _title(info) or "Sin título",
        "channel": clean_text(info.get("channel") or info.get("uploader") or info.get("creator")),
        "channel_url": clean_text(info.get("channel_url") or info.get("uploader_url"), 500),
        "seconds": round(float(seconds), 2) if seconds else None, "live": False,
        "license": license_text, "open_license": is_open_license(license_text),
        "uploaded": "%s-%s-%s" % (day[:4], day[4:6], day[6:8]) if len(day) == 8 and day.isdigit() else "",
        "mb_total": round(size / 1e6, 2) if size else None,
        "audio_only": info.get("vcodec") == "none", "ext": clean_text(info.get("ext"), 10),
        "warnings": license_limits(license_text),
    }


def _title(info):
    title = clean_text(info.get("title"))
    if info.get("extractor_key") == "HTML5MediaEmbed" and str(info.get("id")).endswith("-1"):
        title = title.removesuffix(" (1)")  # yt-dlp numera los vídeos de una página aunque solo haya uno
    return title


def entry_url(entry, parent):
    """La dirección con la que se puede pedir ese elemento por separado."""
    page = entry.get("webpage_url") or ""
    if entry.get("_type") in ("url", "url_transparent"):
        return entry.get("url") or page
    if page and page != parent.get("webpage_url"):
        return page
    formats = [f for f in entry.get("formats") or [entry] if str(f.get("url", "")).startswith("http")]
    return formats[-1]["url"] if formats else page


def describe_list(info, url, limit):
    items = []
    for n, entry in enumerate((e for e in info.get("entries") or [] if e), 1):
        if n > limit:
            break
        title = clean_text(entry.get("title"))
        item = {"n": n, "title": title or "Vídeo %d" % n, "url": "", "key": "", "available": True, "reason": "",
                "channel": clean_text(entry.get("channel") or entry.get("uploader")),
                "seconds": round(float(entry["duration"]), 2) if entry.get("duration") else None}
        # YouTube deja en las listas el hueco de los vídeos que ya no se ven, con el título entre corchetes.
        code = {"[private video]": "private", "[deleted video]": "removed"}.get(title.lower())
        try:
            link = parse_one(entry_url(entry, info))
            item.update(url=link["url"], key=link["key"])
            check_allowed(entry)
        except LinkError as e:
            code = code or e.code
        if code:
            item.update(available=False, reason=LinkError(code).message)
        items.append(item)
    if not items:
        raise LinkError("empty_playlist")
    total = info.get("playlist_count")
    more = len([e for e in info.get("entries") or [] if e]) > limit
    return {"kind": "playlist", "id": clean_text(info.get("id"), 200), "url": url,
            "title": clean_text(info.get("title")) or "Lista", "live": False,
            "channel": clean_text(info.get("channel") or info.get("uploader")),
            "items": items, "total": total or (None if more else len(items)), "truncated": more, "warnings": []}


def op_info(req):
    os.chdir(req["work"])
    log, limit = Log(), min(int(req["limit"]), MAX_LIST)
    with open_ydl(log) as ydl:
        ydl.params["playlist_items"] = "1-%d" % (limit + 1)
        info = extract(ydl, log, req["url"])
        if is_list(info) and len([e for e in info.get("entries") or [] if e]) != 1:
            return describe_list(info, req["url"], limit)
        info = single(ydl, log, info)
        check_allowed(info)
        out = describe(info, req["url"])
    out["warnings"] += _notes(req["url"])
    return out


def _notes(url):
    if "youtube.com/" in url and not js_engine():
        return ["Falta el motor de JavaScript: YouTube puede dar menos calidad o fallar."]
    return []


# ---------------------------------------------------------------- descarga

class Meter:
    """Convierte los avisos de yt-dlp en progreso legible y vigila los topes mientras se baja."""

    def __init__(self, max_mb):
        self.max_bytes, self.last, self.samples = max_mb * 1e6, 0.0, []

    def __call__(self, d):
        if STOP.is_set():
            raise LinkError("cancelled")
        done, total = d.get("downloaded_bytes") or 0, d.get("total_bytes")
        if d["status"] == "finished":
            done = total = done or total or 0
        if max(done, total or 0) > self.max_bytes:
            raise LinkError("too_big", mb=round(max(done, total or 0) / 1e6), limit=round(self.max_bytes / 1e6))
        now = time.monotonic()
        if d["status"] != "finished" and now - self.last < 0.2:
            return
        self.last = now
        guess = total or d.get("total_bytes_estimate")
        check_room(".", max(0, guess - done) if guess else None)
        speed = self._speed(now, done)
        parts, part = d.get("fragment_count"), d.get("fragment_index")
        value = done / total if total else part / parts if parts and part is not None else done / guess if guess else 0
        eta = (guess - done) / speed if guess and speed else None
        send("downloading", value=round(min(1.0, max(0.0, value)), 4), mb=round(done / 1e6, 2),
             mb_total=round(guess / 1e6, 2) if guess else None, speed=round(speed / 1e6, 2) if speed else None,
             eta=round(max(0, eta)) if eta is not None else None)

    def _speed(self, now, done):
        """Media de los últimos segundos: la instantánea salta demasiado para enseñarla."""
        self.samples = [s for s in self.samples if now - s[0] < 4 and s[1] <= done] + [(now, done)]
        (t0, b0) = self.samples[0]
        return (done - b0) / (now - t0) if now - t0 > 0.3 else None


def check_length(seconds, max_minutes):
    if seconds and seconds > max_minutes * 60 + 1:
        raise LinkError("too_long", minutes=time_text(seconds), limit=time_text(max_minutes * 60))


def op_download(req):
    os.chdir(req["work"])
    log = Log()
    meter = Meter(req["max_mb"])
    with open_ydl(log, meter) as ydl:
        info = single(ydl, log, extract(ydl, log, req["url"]))
        check_allowed(info)
        out = describe(info, req["url"])
        out["warnings"] += _notes(req["url"])
        send("info", **out)
        check_length(out["seconds"], req["max_minutes"])
        size = info.get("filesize")
        if size and size > meter.max_bytes:
            raise LinkError("too_big", mb=round(size / 1e6), limit=req["max_mb"])
        wav = (out["seconds"] or 0) * 48000 * 2 * 4 if req["wav"] else 0
        check_room(".", (size or info.get("filesize_approx") or 0) + wav)
        ydl.pieces = (info.get("protocol") or "https") not in ("http", "https")
        state = {"format_id": info.get("format_id"), "ext": info.get("ext"), "size": size}
        if ydl.pieces:
            state["pieces"] = pieces_mark(ydl, log, info, req["url"])
        ydl.file_mark = resume_from(state)
        # Lo que viene por trozos no lleva marca: sería la del último archivo pedido, que puede ser la lista, y la web
        # contestaría a cada trozo con el archivo entero. Ahí decide state["pieces"].
        ydl.resuming = bool(ydl.file_mark) and not ydl.pieces
        try:
            result = fetch(ydl, log, info, req["url"])
        finally:
            save_state(state, ydl.file_mark)
        path = next((os.path.abspath(d["filepath"]) for d in result.get("requested_downloads") or []
                     if d.get("filepath") and os.path.isfile(d["filepath"])), None)
        if not path or not os.path.getsize(path):
            raise LinkError(explain("\n".join(log.warnings)) if log.warnings else "network", "\n".join(log.warnings))
    if req["wav"]:
        send("decoding", value=0.0, eta=None)  # ya está bajado: lo que falta se hace aquí, sin la web
    sound = measure(path)
    if req["max_minutes"] and sound["seconds"]:
        check_length(sound["seconds"], req["max_minutes"])
    if out["mb_total"] is None:
        out["mb_total"] = round(sound["bytes"] / 1e6, 2)
    # La huella se saca aquí y no en el trabajador: con un archivo grande tarda, y si entonces se cierra la app este
    # proceso sigue vivo para borrarlo todo.
    return dict(sound, info=out, file=path, format_id=clean_text(info.get("format_id"), 60), sha256=fingerprint(path),
                tool={"yt_dlp": version_of("yt-dlp")})


MORE_TURNS = 10  # con mala conexión, cuántas veces más se insiste después de que yt-dlp se rinda
STEP = 1e6       # y cuánto tiene que haber avanzado cada una para que valga la pena


def fetch(ydl, log, info, url):
    """Baja el archivo. yt-dlp se rinde al quinto corte aunque entre uno y otro siguiera avanzando: mientras cada vuelta
    traiga algo más, se da otra. Solo con cortes: si la web se calla, insistir sería tener a la persona esperando."""
    for turn in range(MORE_TURNS + 1):
        before = downloaded()
        try:
            return ydl.process_ie_result(info, download=True)
        except Exception as e:
            error = translate(e, log, url)
            if error.code != "network" or downloaded() - before < STEP or turn == MORE_TURNS:
                raise error from e
            ydl.resuming = not ydl.pieces


def downloaded():
    return sum(os.path.getsize(n) for n in os.listdir(".") if n.startswith("audio."))


def pieces_mark(ydl, log, info, url):
    """Una marca de cómo está troceado el audio (cuánto dura y qué tramo es cada trozo), sin las direcciones, que cambian en
    cada visita. Si otro día es distinta, seguir por el trozo tal mezclaría dos versiones."""
    if not str(info.get("protocol")).startswith("m3u8"):
        fragments = info.get("fragments") or []
        lines = [] if callable(fragments) else ["%s %s" % (f.get("duration"), f.get("filesize")) for f in fragments]
    else:
        from yt_dlp.networking import Request

        try:
            with ydl.urlopen(Request(info["url"], headers=info.get("http_headers") or {})) as response:
                text = response.read().decode("utf-8", "replace")
        except Exception as e:
            raise translate(e, log, url) from e
        lines = [line for line in text.splitlines() if line.startswith("#") and "URI=" not in line]
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()[:16]


def fingerprint(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        while block := f.read(1 << 20):
            digest.update(block)
            if STOP.is_set():
                raise LinkError("cancelled")
    return digest.hexdigest()


def resume_from(state):
    """Prepara la continuación de una descarga cortada. Si el formato o los trozos ya no son los mismos, borra lo que
    había y se empieza de cero. Si lo son, devuelve la marca de la versión del archivo que se estaba bajando."""
    partial = [n for n in os.listdir(".") if n.startswith("audio.")]
    try:
        with open("estado.json", encoding="utf-8") as f:
            before = json.load(f)
        os.remove("estado.json")  # se escribe al terminar: si esto se cierra de golpe, lo de aquí ya no es de fiar
        mark = before.pop("mark", "")
    except (OSError, ValueError, AttributeError):
        before, mark = {}, ""
    if before == state:
        return mark
    _remove(*partial)  # insiste un poco: puede tenerlo abierto todavía el proceso de un trabajador recién cerrado
    return ""


def save_state(state, mark):
    try:
        with open("estado.json", "w", encoding="utf-8") as f:
            json.dump(dict(state, mark=mark), f)
    except OSError:
        pass  # sin ficha, la próxima vez se empieza de cero


def measure(path):
    """Códec, frecuencia, canales y duración de verdad. Sin PyAV la descarga vale igual; solo falta el detalle."""
    try:
        from surge_voice import media
    except ImportError:
        return {"container": "", "codec": "", "sample_rate": None, "channels": None, "seconds": None,
                "bytes": os.path.getsize(path)}
    return media.probe(path)


def version_of(package):
    from importlib import metadata

    try:
        return metadata.version(package)
    except metadata.PackageNotFoundError:
        return ""


# ---------------------------------------------------------------- pasar a WAV y autocomprobación

def op_decode(req):
    try:
        from surge_voice import media
    except ImportError as e:
        raise LinkError("tool_missing", e, name=e.name or "av") from e
    before = media.probe(req["in"]) if req.get("probe") else {}
    return dict(before, **media.decode(req["in"], req["out"], sample_rate=req.get("sample_rate") or 0,
                                       max_seconds=req.get("max_seconds") or 0, cancel=STOP.is_set,
                                       progress=lambda value, eta: send("decoding", value=value, eta=eta)))


# Un reproductor inventado con la misma forma que el de YouTube: un reto "n" que da la vuelta al texto y pasa la
# primera letra al final, y una firma que quita dos letras y da la vuelta. Sirve para saber, sin internet, si el
# motor de JavaScript y los guiones de yt-dlp-ejs funcionan juntos en este equipo.
_FAKE_PLAYER = """var _yt_player={};(function(g){var window=this;
var Q=function(u){this.u=u;this.q={}};
Q.prototype.set=function(k,v){this.q[k]=v;return this};
Q.prototype.get=function(k){return this.q[k]};
Q.prototype.clone=function(){return this};
Q.prototype.gira=function(){if(!this.q.n)return;var a=this.q.n.split("");a.reverse();a.push(a.shift());this.q.n=a.join("")};
var firma=function(s){var a=s.split("");a.splice(0,2);a.reverse();return a.join("")};
var crea=function(u,k,s){var x=new Q(u);x.set("alr","yes");s&&x.set(k,encodeURIComponent(firma(decodeURIComponent(s))));return x};
})(_yt_player);"""


def op_selftest(req):
    """Comprueba el motor de JavaScript de punta a punta con las mismas piezas que usa yt-dlp en YouTube."""
    os.chdir(req["work"])
    if not js_engine():
        raise LinkError("js_missing")
    log, start = Log(), time.monotonic()
    with open_ydl(log) as ydl:
        if ydl._request_director is None:  # con pedirlo basta: si el motor de red ya no se deja montar, falla aquí
            raise LinkError("outdated")
        try:
            checked, ok = True, _solve_fake(ydl) == {"abcdef": "edcbaf", "12abc": "cba"}
        except (ImportError, AttributeError, TypeError) as e:
            # yt-dlp ha cambiado sus piezas internas y esta prueba ya no sabe usarlas. No quiere decir que falle.
            checked, ok = False, True
            log.warning("sin comprobar: %s" % e)
    return {"ok": ok, "checked": checked, "ms": round((time.monotonic() - start) * 1000),
            "detail": "\n".join(log.warnings)[-600:]}


def _solve_fake(ydl):
    from yt_dlp.extractor.youtube.jsc import _director, provider

    ie, got, kinds = ydl.get_info_extractor("Youtube"), {}, provider.JsChallengeType
    if not callable(ie._load_player):
        raise TypeError("_load_player")
    ie._load_player = lambda *args, **kwargs: _FAKE_PLAYER
    asked = [provider.JsChallengeRequest(kinds.N, provider.NChallengeInput("p", ["abcdef"])),
             provider.JsChallengeRequest(kinds.SIG, provider.SigChallengeInput("p", ["12abc"]))]
    for _, response in _director.initialize_jsc_director(ie).bulk_solve(asked):
        got.update(response.output.results)
    return got


OPS = {"info": op_info, "download": op_download, "decode": op_decode, "selftest": op_selftest}


# ---------------------------------------------------------------- arranque

def _until_closed():
    """Vuelve cuando se cierra la entrada. En Windows no vale quedarse leyendo: mientras un hilo espera a que llegue algo por
    una tubería, cualquier otro que le pregunte algo se queda parado para siempre, y numpy lo hace al cargarse. Ahí se
    baja la canción entera y no se pasa de ese punto. Se mira cada poco, que no molesta a nadie."""
    if os.name == "nt":
        import ctypes
        import msvcrt

        peek = ctypes.WinDLL("kernel32").PeekNamedPipe
        peek.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
        pipe = msvcrt.get_osfhandle(0)
        while peek(pipe, None, 0, None, None, None):  # falla en cuanto no queda nadie al otro lado
            time.sleep(0.2)
        return
    try:
        while os.read(0, 4096):
            pass
    except OSError:
        pass


def _watch_parent(cleanup):
    """Espera a que se cierre la entrada: solo pasa cuando el trabajador ha desaparecido."""
    _until_closed()
    STOP.set()
    time.sleep(0.5)  # la tarea ve el aviso y suelta lo que estaba leyendo
    os.closerange(3, 1024)  # y se cierra lo que siga abierto: Windows no deja borrar un archivo en uso
    os.chdir(tempfile.gettempdir())
    for work in cleanup:
        _sweep(work)  # salvo que la persona ya haya vuelto a pedir lo mismo y la carpeta sea de otro
    os._exit(3)


def memory_meter():
    """Una función que dice cuántos MB ocupa ahora mismo este proceso, o None si el sistema no lo cuenta. Se mide desde
    dentro porque en Windows el proceso que ve el trabajador es solo el lanzador del entorno."""
    if os.name == "nt":
        import ctypes

        kernel, numbers = ctypes.WinDLL("kernel32"), (ctypes.c_size_t * 9)()  # PROCESS_MEMORY_COUNTERS, en 64 bits
        kernel.GetCurrentProcess.restype = ctypes.c_void_p
        me = ctypes.c_void_p(kernel.GetCurrentProcess())

        def used():
            kernel.K32GetProcessMemoryInfo(me, numbers, ctypes.sizeof(numbers))
            return numbers[2] / 1e6  # WorkingSetSize
    elif os.path.exists("/proc/self/statm"):
        page = os.sysconf("SC_PAGE_SIZE") / 1e6

        def used():
            with open("/proc/self/statm") as f:
                return int(f.read().split()[1]) * page
    else:
        return None
    return used


def _watch_memory(limit):
    used = memory_meter()
    if not used:
        return
    while (now := used()) < limit:
        time.sleep(0.05)
    try:
        send("error", code="too_heavy", fields={}, detail="%d MB" % now)
    finally:
        os._exit(0)  # sin esperar a nadie: lo que se lo está comiendo sigue en marcha


def _read_request():
    data = b""
    while not data.endswith(b"\n"):
        block = os.read(0, 65536)
        if not block:
            os._exit(3)
        data += block
    return json.loads(data)


def main():
    global _out
    # Los avisos salen por una copia de la salida; lo que imprima cualquier biblioteca va a la de errores.
    _out = os.fdopen(os.dup(1), "wb", buffering=0)
    os.dup2(2, 1)
    req = _read_request()
    watcher = threading.Thread(target=_watch_parent, args=(req.get("cleanup") or [],), daemon=True)
    watcher.start()
    threading.Thread(target=_watch_memory, args=(req.get("max_memory_mb") or MAX_MEMORY_MB,), daemon=True).start()
    try:
        sys.addaudithook(GUARD)
        answer = "result", OPS[req["op"]](req)
    except LinkError as e:
        answer = "error", {"code": e.code, "fields": e.fields, "detail": e.detail}
    except BaseException as e:
        code = GUARD.blocked.code if GUARD.blocked else explain(e)
        answer = "error", {"code": code, "fields": {}, "detail": traceback.format_exc()[-1500:]}
    try:
        send(answer[0], **answer[1])
    except (OSError, ValueError):
        watcher.join()  # nadie escucha: el trabajador ya no está y hay que esperar a que se limpie lo bajado
    if STOP.is_set():
        watcher.join()
    os._exit(0)  # sin esperar a hilos ni a conexiones a medias


if __name__ == "__main__":
    main()
