"""Estado de las herramientas para traer audio desde enlaces: qué hay instalado, si sirve y cómo se actualiza.

YouTube cambia cada pocas semanas y yt-dlp saca versión nueva para seguirle. Aquí se prepara la orden exacta de pip,
lo que se va a bajar y la orden para volver atrás; quien decide y la ejecuta es la app, después de preguntar.
Solo biblioteca estándar."""
import datetime
import json
import os
import re
import ssl
import subprocess
import sys
import sysconfig
import urllib.request
from importlib import metadata

from .links_errors import LinkError

PACKAGES = ("yt-dlp", "yt-dlp-ejs", "deno", "av", "numpy", "certifi", "pycryptodomex")
REQUIREMENTS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "requirements-enlaces.txt")
STALE_DAYS = 60
PIP = ["-m", "pip", "install", "--disable-pip-version-check", "--no-input", "--progress-bar", "off",
       "--only-binary=:all:"]


def installed():
    out = {}
    for name in PACKAGES:
        try:
            out[name] = metadata.version(name)
        except metadata.PackageNotFoundError:
            out[name] = ""
    return out


def wanted():
    """Versiones que fija requirements-enlaces.txt."""
    try:
        with open(REQUIREMENTS, encoding="utf-8") as f:
            return dict(re.findall(r"^([A-Za-z0-9_.-]+)==([0-9][\w.]*)", f.read(), re.M))
    except OSError:
        return {}


def check():
    """Fotografía de la instalación, sin usar internet."""
    now, asked = installed(), wanted()
    missing = [n for n in PACKAGES if not now[n]]
    if missing and not asked:  # sin la lista, pip no sabría qué instalar: el botón no arreglaría nada
        raise LinkError("app_incomplete", "no está %s" % REQUIREMENTS)
    js, needed = _engine(), _solver_needed()
    solver_ok = bool(now["yt-dlp-ejs"]) and (not needed or _same_minor(now["yt-dlp-ejs"], needed))
    age = _age_days(now["yt-dlp"])
    out = {
        "ready": not missing and js["ok"] and solver_ok, "missing": missing,
        "packages": {n: {"installed": now[n], "wanted": asked.get(n, "")} for n in PACKAGES},
        "js": js, "solver": {"ok": solver_ok, "installed": now["yt-dlp-ejs"], "needed": needed},
        "age_days": age, "stale": age is not None and age > STALE_DAYS,
        "install_args": PIP + ["-r", REQUIREMENTS],
    }
    out["message"] = _message(out)
    return out


def _message(state):
    if state["missing"]:
        return "Falta instalar «Audio desde enlaces»."
    if not state["js"]["ok"]:
        return LinkError("js_missing").message
    if not state["solver"]["ok"]:
        return "Las piezas de «Audio desde enlaces» no son de la misma versión. Repara la instalación."
    if state["stale"]:
        return ("La herramienta de descarga tiene %d días. Si algún vídeo falla, busca una actualización."
                % state["age_days"])
    return "«Audio desde enlaces» está listo."


def _engine():
    path = os.path.join(sysconfig.get_path("scripts"), "deno.exe" if os.name == "nt" else "deno")
    if not os.path.isfile(path):
        return {"ok": False, "path": "", "version": ""}
    flags = {"creationflags": subprocess.CREATE_NO_WINDOW} if os.name == "nt" else {}
    try:
        # Un minuto: la primera vez, el antivirus de Windows puede entretenerse mirando un programa de 100 MB.
        text = subprocess.run([path, "--version"], capture_output=True, text=True, timeout=60, stdin=subprocess.DEVNULL,
                              env=dict(os.environ, DENO_NO_UPDATE_CHECK="1", NO_COLOR="1"), **flags).stdout
    except (OSError, subprocess.SubprocessError):  # por ejemplo, si el antivirus no lo deja arrancar
        return {"ok": False, "path": path, "version": ""}
    found = re.match(r"deno (\S+)", text)
    return {"ok": bool(found), "path": path, "version": found.group(1) if found else ""}


def _solver_needed():
    """La versión de yt-dlp-ejs que pide el yt-dlp instalado: tienen que ir a juego."""
    try:
        return _pinned(metadata.requires("yt-dlp") or [], "yt-dlp-ejs")
    except metadata.PackageNotFoundError:
        return ""


def _pinned(requires, name, sign="=="):
    for line in requires:
        found = re.match(re.escape(name) + r"\s*\(?" + re.escape(sign) + r"\s*([0-9][\w.]*)", line)
        if found:
            return found.group(1)
    return ""


def _numbers(version):
    return tuple(int(n) for n in re.findall(r"\d+", version))


def _same_minor(a, b):
    return _numbers(a)[:2] == _numbers(b)[:2]


def _age_days(version):
    try:
        year, month, day = _numbers(version)[:3]
        return max(0, (datetime.date.today() - datetime.date(year, month, day)).days)
    except ValueError:
        return None


# ---------------------------------------------------------------- actualizar (usa internet: solo si se pide)

def update_plan():
    """Mira en PyPI si hay un yt-dlp más nuevo. No instala nada: devuelve qué se bajaría, cuánto ocupa, la orden de
    pip y la orden para volver a lo de ahora."""
    now = installed()
    if not now["yt-dlp"]:
        raise LinkError("tool_missing", name="yt-dlp")
    latest = _pypi("yt-dlp")
    requires = latest["info"].get("requires_dist") or []
    python = re.search(r">=\s*(\d+)\.(\d+)", latest["info"].get("requires_python") or "")
    fits = not python or sys.version_info[:2] >= (int(python.group(1)), int(python.group(2)))
    target = {"yt-dlp": latest["info"]["version"], "yt-dlp-ejs": _pinned(requires, "yt-dlp-ejs") or now["yt-dlp-ejs"]}
    least = _pinned(requires, "deno", ">=")
    if least and _numbers(now["deno"]) < _numbers(least):
        target["deno"] = _pypi("deno")["info"]["version"]
    newer = _numbers(target["yt-dlp"]) > _numbers(now["yt-dlp"])
    changes = [{"name": n, "from": now[n], "to": v, "mb": _size_mb(n, v)}
               for n, v in target.items() if newer and fits and _numbers(v) != _numbers(now[n])]
    return {
        "available": bool(changes), "packages": changes, "mb": round(sum(c["mb"] for c in changes), 1),
        "source": "pypi.org", "python_ok": fits,
        # --no-deps: solo se baja lo que se ha enseñado en la pregunta, ni un paquete más.
        "args": PIP + ["--no-deps"] + ["%s==%s" % (c["name"], c["to"]) for c in changes] if changes else [],
        "rollback_args": PIP + ["--no-deps"] + ["%s==%s" % (c["name"], c["from"]) for c in changes] if changes else [],
    }


def _pypi(name, version=""):
    url = "https://pypi.org/pypi/%s%s/json" % (name, "/" + version if version else "")
    context = ssl.create_default_context()
    try:
        import certifi

        context.load_verify_locations(cafile=certifi.where())
    except (ImportError, OSError):
        pass
    try:
        with urllib.request.urlopen(url, timeout=15, context=context) as r:
            return json.load(r)
    except (OSError, ValueError) as e:
        raise LinkError("no_update_info", e) from e


def _size_mb(name, version):
    """Lo que ocupa el paquete que pip elegiría en este equipo."""
    system = "win_amd64" if os.name == "nt" else "x86_64"
    for f in _pypi(name, version)["urls"]:
        if f["filename"].endswith("none-any.whl") or (f["filename"].endswith(".whl") and system in f["filename"]
                                                      and "musllinux" not in f["filename"]
                                                      and "macosx" not in f["filename"]):
            return round(f["size"] / 1e6, 2)
    return 0.0
