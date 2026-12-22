"""Servidor web de mentira para las pruebas de enlaces: sirve archivos de verdad desde 127.0.0.1 y sabe portarse mal
(cortar a mitad, ir despacio, quedarse callado, redirigir a donde no debe, mandar páginas que no acaban nunca)."""
import hashlib
import os
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlsplit

TYPES = {".m4a": "audio/mp4", ".mp4": "video/mp4", ".webm": "audio/webm", ".opus": "audio/ogg", ".ogg": "audio/ogg",
         ".mp3": "audio/mpeg", ".flac": "audio/flac", ".wav": "audio/wav", ".html": "text/html; charset=utf-8",
         ".xml": "application/rss+xml; charset=utf-8", ".m3u8": "application/vnd.apple.mpegurl", ".ts": "video/mp2t",
         ".mpd": "application/dash+xml", ".m4s": "video/iso.segment", ".mkv": "video/x-matroska", ".mov": "video/quicktime"}


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):
        pass

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        site, parts = self.server, urlsplit(self.path)
        path = unquote(parts.path)
        site.log.append((path, self.headers.get("Range"), self.headers.get("If-Range")))
        site.agents.append(dict(self.headers))
        site.queries.append(parts.query)
        if path == "/redirige":
            return self._head(302, {"Location": parse_qs(parts.query)["a"][0], "Content-Length": "0"})
        if path in site.broken:
            return self._head(503, {"Content-Length": "0"})
        if path.startswith("/estado/"):
            return self._head(int(path.split("/")[2]), {"Content-Length": "0"})
        if path in site.silent:
            site.closing.wait(60)  # la web acepta la conexión y no contesta nunca
            return None
        if path not in site.files:
            return self._head(404, {"Content-Length": "0"})
        if path in site.swaps and len(site.asked(path)) >= site.swaps[path][0]:
            site.files[path] = site.swaps.pop(path)[1]  # desde esa petición, la web da otra versión del archivo
            site.drops.pop(path, None)  # y ya no se corta
        if path in site.bombs:
            return self._bomb(site.files[path])
        self._file(path, site.files[path])

    def _head(self, status, headers):
        self.send_response(status)
        for k, v in headers.items():
            self.send_header(k, v)
        self.end_headers()

    def _bomb(self, packed):
        """Una página que ocupa poquísimo comprimida y cientos de megas al abrirla."""
        self._head(200, {"Content-Type": "text/html", "Content-Encoding": "gzip", "Content-Length": str(len(packed))})
        self._send("", packed)

    def _file(self, path, body):
        site, start = self.server, 0
        tag = '"%s"' % hashlib.md5(body).hexdigest()
        headers = {"Content-Type": TYPES.get(os.path.splitext(path)[1], "application/octet-stream"), "ETag": tag,
                   "Accept-Ranges": "bytes"}
        wanted, status, end = self.headers.get("Range"), 200, len(body) - 1
        if wanted and self.headers.get("If-Range", tag) == tag and path not in site.whole:
            first, _, last = wanted.removeprefix("bytes=").partition("-")
            start, end = int(first), min(int(last or end), end)
            if start > end:
                return self._head(416, {"Content-Range": "bytes */%d" % len(body), "Content-Length": "0"})
            status, headers["Content-Range"] = 206, "bytes %d-%d/%d" % (start, end, len(body))
        if path not in site.unsized:
            headers["Content-Length"] = str(end - start + 1)
        else:
            headers["Connection"], self.close_connection = "close", True
        self._head(status, headers)
        if self.command == "HEAD":
            return
        limit = end + 1
        if path in site.drops and len(site.asked(path)) > 1:  # se corta siempre, a los tantos bytes de cada conexión
            limit = min(limit, start + site.drops[path])
        # Corta la conexión al llegar a ese byte, tantas veces como se diga. La primera petición no cuenta: con ella
        # yt-dlp solo mira qué tipo de archivo es y cierra.
        if site.cuts.get(path) and len(site.asked(path)) > 1:
            at, times = site.cuts[path]
            if times > 0 and start < at < limit:
                site.cuts[path], limit = (at, times - 1), at
                if path in site.dying:  # y desde ahí la web ya no contesta bien: se agotan los reintentos
                    site.broken.add(path)
        if path in site.stalls and len(site.asked(path)) > 1:  # manda hasta ahí y se queda callada, sin cortar
            limit = max(start, min(limit, site.stalls[path]))
            self._send(path, body[start:limit])
            site.closing.wait(300)
            self.close_connection = True
            return
        self._send(path, body[start:limit])
        if limit <= end:
            self.close_connection = True

    def _send(self, path, data):
        speed = self.server.speeds.get(path)
        step = max(1024, speed // 20) if speed else 1 << 16
        try:
            for i in range(0, len(data), step):
                self.wfile.write(data[i:i + step])
                if speed:
                    self.wfile.flush()
                    if self.server.closing.wait(step / speed):
                        return
        except OSError:
            self.close_connection = True  # el cliente se ha ido: justo lo que pasa al cancelar


class Site(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Handler)
        self.closing = threading.Event()
        self.files = {}
        self.reset()
        threading.Thread(target=self.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True).start()

    def reset(self):
        self.log, self.agents, self.queries = [], [], []
        self.cuts, self.speeds, self.stalls, self.drops, self.swaps = {}, {}, {}, {}, {}
        self.silent, self.unsized, self.broken, self.dying, self.whole, self.bombs = (set() for _ in range(6))

    def url(self, path):
        return "http://127.0.0.1:%d%s" % (self.server_port, path)

    def handle_error(self, request, client_address):
        pass  # conexiones cerradas por el cliente: esperado en estas pruebas

    def stop(self):
        self.closing.set()
        self.shutdown()
        self.server_close()

    def asked(self, path):
        """Rangos con los que se ha pedido ese archivo."""
        return [r for p, r, _ in self.log if p == path]


def ffmpeg(*args):
    subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-threads", "1", *args], check=True,
                   stdin=subprocess.DEVNULL)


TONE = ["-f", "lavfi", "-i", "aevalsrc='0.4*sin(2*PI*330*t)|0.3*sin(2*PI*495*t)':s=%d:d=%g"]


def make_media(folder):
    """Archivos de verdad en los formatos que dan las webs: tono de 330 Hz a la izquierda y 495 Hz a la derecha."""
    out = {}

    def add(name, *args, rate=44100, seconds=3.0):
        path = os.path.join(folder, name)
        ffmpeg(*(a % (rate, seconds) if "%d" in a else a for a in TONE), *args, path)
        out[name] = path

    add("a.m4a", "-c:a", "aac", "-b:a", "128k")
    add("b.webm", "-c:a", "libopus", "-b:a", "96k", rate=48000)
    add("c.opus", "-c:a", "libopus", "-b:a", "96k", rate=48000)
    add("d.ogg", "-c:a", "libvorbis")
    add("e.mp3", "-c:a", "libmp3lame", "-b:a", "128k")
    add("f.flac", "-c:a", "flac")
    add("g.wav", "-c:a", "pcm_s16le")
    add("mono.m4a", "-ac", "1", "-c:a", "aac")
    add("w.wma", "-c:a", "wmav2")
    video = ["-f", "lavfi", "-i", "testsrc=s=160x90:r=10:d=3", "-map", "0:a", "-map", "1:v", "-c:v", "libx264", "-preset",
             "ultrafast", "-c:a", "aac"]
    add("h.mp4", *video, "-movflags", "+faststart")
    add("k.mkv", *video)
    add("m.mov", *video)
    mute = os.path.join(folder, "mudo.mp4")
    ffmpeg("-f", "lavfi", "-i", "testsrc=s=160x90:r=10:d=2", "-c:v", "libx264", "-preset", "ultrafast", mute)
    out["mudo.mp4"] = mute
    add("largo.mp3", "-c:a", "libmp3lame", "-b:a", "320k", seconds=60.0)
    hls = os.path.join(folder, "hls")
    os.makedirs(hls, exist_ok=True)
    ffmpeg("-i", out["a.m4a"], "-c", "copy", "-f", "hls", "-hls_time", "1", "-hls_list_size", "0",
           "-hls_segment_filename", os.path.join(hls, "p%d.ts"), os.path.join(hls, "lista.m3u8"))
    out.update({"hls/" + n: os.path.join(hls, n) for n in os.listdir(hls)})
    one = os.path.join(folder, "uno")  # lo mismo en un solo archivo: cada trozo es un tramo (EXT-X-BYTERANGE)
    os.makedirs(one, exist_ok=True)
    ffmpeg("-i", out["a.m4a"], "-c", "copy", "-f", "hls", "-hls_time", "0.5", "-hls_list_size", "0", "-hls_flags", "single_file",
           os.path.join(one, "lista.m3u8"))
    out.update({"uno/" + n: os.path.join(one, n) for n in os.listdir(one)})
    secret = os.path.join(folder, "cifrado")  # y con los trozos cifrados: la clave está en la web, al lado de la lista
    os.makedirs(secret, exist_ok=True)
    with open(os.path.join(secret, "clave.bin"), "wb") as f:
        f.write(bytes(range(16)))
    with open(os.path.join(folder, "clave.txt"), "w") as f:
        f.write("clave.bin\n%s\n" % os.path.join(secret, "clave.bin"))
    ffmpeg("-i", out["largo.mp3"], "-c", "copy", "-f", "hls", "-hls_time", "60", "-hls_list_size", "0", "-hls_key_info_file",
           os.path.join(folder, "clave.txt"), "-hls_segment_filename", os.path.join(secret, "p%d.ts"), os.path.join(secret, "lista.m3u8"))
    out.update({"cifrado/" + n: os.path.join(secret, n) for n in os.listdir(secret)})
    dash = os.path.join(folder, "dash")
    os.makedirs(dash, exist_ok=True)
    ffmpeg("-i", out["a.m4a"], "-c", "copy", "-f", "dash", "-seg_duration", "1", os.path.join(dash, "lista.mpd"))
    out.update({"dash/" + n: os.path.join(dash, n) for n in os.listdir(dash)})
    return out


def wait_until(condition, seconds=10):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if condition():
            return True
        time.sleep(0.02)
    return False
