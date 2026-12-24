"""Órdenes del trabajador para traer audio desde enlaces. Mismo protocolo que voice_worker.py: una línea JSON por
aviso. Se cargan al instante: ni PyTorch ni yt-dlp se tocan hasta que hacen falta.

  links-check   {"online"?, "selftest"?}                          qué hay instalado y si hay versión nueva
  links-info    {"text"} o {"links": [{"id","url"}]}, "resolve"?  enlaces de un texto y datos de cada vídeo
  links-get     {"links": [{"id","url","rights"}], "out_dir", "max_minutes", "max_mb"}   descarga y pasa a WAV
  links-clean   {"out_dir"}                                       borra lo que quedó a medias
  media-decode  {"in", "out", "sample_rate"?, "max_minutes"?}     cualquier audio o vídeo a WAV

Las que tardan admiten "cancel_file": la app crea ese archivo y la tarea para en menos de dos segundos y sin dejar
restos. Vacío lo para todo; con identificadores (uno por línea), solo esos elementos. Lo que no se sabe (por ejemplo,
cuánto falta) no se manda: ningún campo llega con null."""
import os
import threading
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

from . import links, links_tools
from .links_errors import LinkError, explain

# YouTube deja ver unos 300 vídeos por hora sin cuenta, y mirar los datos cuenta igual que bajar. Pasarse supone una
# hora de bloqueo, así que ni se miran listas enormes una a una ni se baja sin respirar.
# https://github.com/yt-dlp/yt-dlp/wiki/Extractors (la wiki recomienda de 5 a 10 segundos entre vídeos)
MAX_LOOKUPS = 50
PAUSE_AFTER = 10
PAUSE_SECONDS = 5

_say_lock = threading.Lock()
_emit = None


def register(commands, emit):
    """Añade estas órdenes a las del trabajador."""
    global _emit
    _emit = emit
    commands.update({name: _guarded(f) for name, f in {
        "links-check": cmd_check, "links-info": cmd_info, "links-get": cmd_get, "links-clean": cmd_clean,
        "media-decode": cmd_decode}.items()})


def _guarded(command):
    """Los errores previstos salen con su código además de con su mensaje."""
    def run(req):
        try:
            command(req)
        except LinkError as e:
            say(event="error", message=e.message, code=e.code, retry=e.retry, detail=e.detail)
            raise SystemExit(1) from None
    return run


def say(**event):
    with _say_lock:  # links-info pregunta por varios vídeos a la vez
        _emit(**_known(event))


def _known(value):
    if isinstance(value, dict):
        return {k: _known(v) for k, v in value.items() if v is not None}
    return [_known(v) for v in value] if isinstance(value, list) else value


class Cancel:
    def __init__(self, path):
        self.path = path or ""

    def __call__(self, item=None):
        """True si hay que pararlo todo o, si se da un identificador, también si hay que parar ese elemento."""
        ids = self._ids()
        if ids == []:
            time.sleep(0.03)  # puede que la app lo acabe de crear y aún no haya escrito dentro
            ids = self._ids()
        return ids is not None and (not ids or item in ids)

    def _ids(self):
        if not self.path:
            return None
        try:
            with open(self.path, encoding="utf-8") as f:
                return [line.strip() for line in f if line.strip()]
        except OSError:
            return None


# ---------------------------------------------------------------- órdenes

def cmd_check(req):
    state = links_tools.check()
    if req.get("selftest") and state["ready"]:
        state["selftest"] = links.selftest()
        if not state["selftest"]["ok"]:
            state.update(ready=False, message="La herramienta de descarga no funciona bien en este equipo. Repara la "
                                              "instalación y revisa que el antivirus no la bloquee.")
    if req.get("online") and "yt-dlp" not in state["missing"]:
        state["update"] = links_tools.update_plan()
    say(event="result", **state)


def cmd_info(req):
    cancel, limit = Cancel(req.get("cancel_file")), req.get("limit") or links.MAX_LIST
    parsed = {"rejected": [], "repeated": []}
    if "text" in req:
        parsed = links.parse_links(req["text"])
        items = [dict(link, id=str(n)) for n, link in enumerate(parsed["links"], 1)]
    else:
        items = [_item(x, n) for n, x in enumerate(req.get("links") or [], 1)]
    say(event="links", links=items, rejected=parsed["rejected"], repeated=parsed["repeated"])
    out, blocked = [], set()
    if req.get("resolve", True):
        # De tres en tres: casi todo el tiempo es esperar a la web, y más a la vez parecería un ataque.
        with ThreadPoolExecutor(max_workers=3) as pool:
            for n, item in enumerate(pool.map(lambda x: _one_info(x, cancel, limit, blocked), items[:MAX_LOOKUPS]), 1):
                out.append(item)
                say(event="progress", stage="Mirando los enlaces", value=round(n / min(len(items), MAX_LOOKUPS), 4))
        for item in items[MAX_LOOKUPS:]:
            out.append({"id": item["id"], "state": "later", "message": "Se han mirado los %d primeros. Los datos de este "
                                                                       "saldrán al bajarlo." % MAX_LOOKUPS})
            say(event="item", **out[-1])
    say(event="result", links=items, rejected=parsed["rejected"], repeated=parsed["repeated"], items=out,
        cancelled=any(i["state"] == "cancelled" for i in out))


def _item(entry, n):
    entry = entry if isinstance(entry, dict) else {"url": entry}
    return {"id": str(entry.get("id") or n), "url": str(entry.get("url") or ""), "rights": entry.get("rights"),
            "title": entry.get("title") or ""}


def _one_info(item, cancel, limit, blocked):
    site = ""
    try:
        if cancel(item["id"]):
            raise LinkError("cancelled")
        site = links.parse_one(item["url"])["site"]
        if site in blocked:
            raise LinkError("blocked")  # insistir solo alarga el bloqueo
        data = links.info(item["url"], lambda: cancel(item["id"]), limit)
        out = dict(data, id=item["id"], state="info", video_id=data["id"])
    except Exception as e:
        out = _failed(item["id"], e)
        if out["code"] == "blocked":
            blocked.add(site)
    say(event="item", **out)
    return out


def _failed(item, e):
    if not isinstance(e, LinkError):  # algo que no estaba previsto: se cuenta igual y se sigue con los demás
        e = LinkError(explain(e), traceback.format_exc())
    out = {"id": item, "state": "cancelled" if e.code == "cancelled" else "error", "code": e.code, "message": e.message,
           "retry": e.retry}
    if e.detail and e.code != "cancelled":
        out["detail"] = e.detail[-600:]  # para el registro de la app, no para la pantalla
    return out


def cmd_get(req):
    items = [_item(x, n) for n, x in enumerate(req.get("links") or [], 1)]
    if not items:
        raise LinkError("bad_link", "la petición no trae enlaces")
    if not req.get("out_dir"):
        raise LinkError("cannot_write", "falta out_dir")
    folder = os.path.abspath(req["out_dir"])
    try:
        os.makedirs(folder, exist_ok=True)
    except OSError as e:
        raise LinkError("cannot_write", e) from e
    links.clean_partials(folder, links.KEEP_PARTIAL_DAYS)
    batch = Batch(req, folder, len(items))
    results = [batch.run(n, item) for n, item in enumerate(items)]
    count = {s: sum(1 for r in results if r["state"] == s) for s in ("done", "error", "cancelled")}
    say(event="progress", stage="Listo", value=1.0)
    say(event="result", items=results, done=count["done"], failed=count["error"], cancelled=count["cancelled"],
        out_dir=folder, seconds=round(sum(r.get("seconds") or 0 for r in results if r["state"] == "done"), 2),
        mb=round(sum(r.get("mb") or 0 for r in results if r["state"] == "done"), 2))


class Batch:
    """Un pedido de varios enlaces, uno detrás de otro. El que falla se cuenta y se sigue con el siguiente."""

    def __init__(self, req, folder, total):
        self.folder, self.total = folder, total
        self.limits = {k: req.get(k) for k in ("max_minutes", "max_mb")}
        self.cancel = Cancel(req.get("cancel_file"))
        self.force = bool(req.get("force"))
        self.ready = {}       # vídeo -> con qué identificador se bajó, por si el mismo enlace viene dos veces
        self.blocked = set()  # webs que ya han pedido parar
        self.asked = 0        # vídeos pedidos a YouTube en esta tanda
        self.tired = False    # toca pausa antes del siguiente
        self.times = []       # lo que ha tardado cada uno, para calcular cuánto falta
        self.value = 0.0      # la barra general
        self.online = True    # se está hablando con la web, y no abriendo ya lo bajado

    def run(self, n, item):
        name, site, self.started, self.value, self.online = item["id"], "", time.monotonic(), n / self.total, True
        try:
            if self.cancel(name):
                raise LinkError("cancelled")
            links.check_rights(item["rights"])
            link = links.parse_one(item["url"])
            site = link["site"]
            if link["key"] in self.ready:  # ya está en la carpeta: solo falta apuntar la declaración que trae este
                out = dict(self._download(n, name, link, item, False), duplicate_of=self.ready[link["key"]])
            elif site in self.blocked:
                raise LinkError("blocked")  # insistir solo alarga el bloqueo
            else:
                if site == "YouTube" and self.tired:
                    self._rest(n, name)
                out = self._download(n, name, link, item, self.force)
        except Exception as e:
            out = _failed(name, e)
            if out["code"] == "blocked":
                self.blocked.add(site)
        say(event="item", **out)
        return out

    def _download(self, n, name, link, item, force):
        data = {}
        try:
            data = links.download(link["url"], self.folder, lambda s, d: self._tell(n, name, s, d),
                                  lambda: self.cancel(name), self.limits, item["rights"], wav=True, force=force,
                                  title=item["title"])
        finally:
            if link["site"] == "YouTube" and not data.get("already"):
                self.asked += 1
                self.tired = self.asked >= PAUSE_AFTER
        if not data["already"]:
            self.times.append(time.monotonic() - self.started)
        self.ready.setdefault(link["key"], name)
        return dict(data, id=name, state="done", video_id=data["id"])

    def _rest(self, n, name):
        say(event="progress", stage="Pausa corta para que YouTube no frene la descarga", value=round(n / self.total, 4),
            eta=self._left(n))
        end = time.monotonic() + PAUSE_SECONDS
        while time.monotonic() < end:
            if self.cancel(name):
                raise LinkError("cancelled")
            time.sleep(0.05)
        self.tired = False

    def _tell(self, n, name, state, data):
        if state == "info":
            say(event="item", **dict(data, id=name, state="info", video_id=data["id"]))
            return
        if state == "waiting":
            text = "La web tarda en contestar. Esperando %d de %d" if self.online else "Abriendo el audio %d de %d"
            say(event="progress", stage=text % (n + 1, self.total), value=round(self.value, 4))
            return
        self.online = state != "decoding"
        say(event="item", **dict(data, id=name, state=state))
        # La barra general: bajar es casi todo; pasar a WAV, el último trozo.
        part = 0.9 * data["value"] if state == "downloading" else 0.9 + 0.1 * data["value"]
        verb = "Bajando" if state == "downloading" else "Convirtiendo"
        self.value = (n + part) / self.total
        say(event="progress", stage="%s %d de %d" % (verb, n + 1, self.total), value=round(self.value, 4),
            eta=self._left(n, data.get("eta")))

    def _left(self, n, eta=None):
        """Segundos que faltan para acabar toda la tanda, según lo que tarda cada vídeo. None si no se sabe."""
        gone = time.monotonic() - self.started
        if eta is None:  # recién empezado, o la web no dice cuánto pesa: se cuenta con que tarde como los otros
            eta = sum(self.times) / len(self.times) - gone if self.times else 0
            if eta <= 0:
                return None
        mean = (sum(self.times) + gone + eta) / (len(self.times) + 1)
        return round(eta + mean * (self.total - n - 1))


def cmd_clean(req):
    say(event="result", freed_mb=links.clean_partials(req["out_dir"]))


def cmd_decode(req):
    cancel = Cancel(req.get("cancel_file"))
    say(event="result", **links.convert(
        req["in"], req["out"], int(req.get("sample_rate") or 0), float(req.get("max_minutes") or 0),
        lambda state, d: state == "decoding" and say(event="progress", stage="Convirtiendo el audio", **d), cancel))
