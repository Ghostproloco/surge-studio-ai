"""Ordenes del motor de musica: mirar como esta, bajar sus archivos y hacer musica."""
import os
import shutil
import sys
import time

from . import weights

ROOM = 1.15  # sitio que se pide en el disco por cada byte que falta: el archivo a medias y algo de aire


def _say(worker, stage, value, **more):
    worker.emit(event="progress", stage=stage, value=round(min(1.0, max(0.0, float(value))), 4), **more)


def check(worker, req):
    """Que hay instalado y en que se va a calcular. No carga ninguna red."""
    out = {"python": sys.version.split()[0], "models": {}, "license": weights.LICENSE, "site": weights.SITE}
    for name in weights.MODELS:
        gone = weights.missing(req["folder"], name)
        out["models"][name] = {"ready": not gone, "missing": gone, "megabytes": weights.megabytes(name)}
    import torch

    out.update(torch=torch.__version__, device="cpu", gpu="", vram=0)
    if torch.cuda.is_available():
        ok, why = worker.gpu_supported()
        p = torch.cuda.get_device_properties(0)
        out.update(gpu=p.name, vram=round(p.total_memory / 2**30, 1), device="cuda" if ok else "cpu", why=why)
    elif torch.version.cuda is None:
        out["why"] = "Está instalado el motor de música para el procesador."
    for package in ("diffusers", "transformers", "safetensors"):
        out[package] = __import__(package).__version__
    worker.emit(event="result", **out)


def get(worker, req):
    """Baja lo que falte de ese modelo, comprueba su huella y sigue por donde iba si se corta."""
    from surge_voice.commands_sing import fetch

    folder, name = req["folder"], req.get("model", "normal")
    files = weights.files(name)
    os.makedirs(folder, exist_ok=True)
    gone = weights.missing(folder, name)
    size = sum(files[r][1] for r in gone)
    have = sum(os.path.getsize(p) for r in gone if os.path.isfile(p := os.path.join(folder, *r.split("/")) + ".part"))
    free = shutil.disk_usage(folder).free
    if (size - have) * ROOM > free:
        raise ValueError("No cabe: faltan por bajar %.1f GB y en ese disco quedan %.1f. Haz sitio y vuelve a intentarlo." % ((size - have) / 1e9, free / 1e9))
    done, t0, first = 0, time.time(), None
    for rel in gone:
        url, bytes_, sha = files[rel]

        def told(n, notice=""):
            nonlocal first
            now = done + n
            first = now if first is None else first
            speed = (now - first) / max(1.0, time.time() - t0)
            left = (size - now) / speed if speed > 5e4 else 0
            _say(worker, notice or "Bajando la IA de música (%.1f de %.1f GB)" % (now / 1e9, size / 1e9), 0.98 * now / max(1, size), left=int(left))

        fetch(url, os.path.join(folder, *rel.split("/")), bytes_, sha, told, what="la IA de música")
        weights.mark(folder, rel)
        done += bytes_
    late = weights.unverified(folder, name)
    for i, rel in enumerate(late):  # los que ya estaban y nadie habia comprobado
        _say(worker, "Comprobando los archivos", 0.98 + 0.02 * i / len(late))
        if weights.sha256(os.path.join(folder, *rel.split("/"))) != files[rel][2]:
            os.remove(os.path.join(folder, *rel.split("/")))
            raise ValueError("Un archivo de la IA de música estaba dañado y se ha borrado. Pulsa otra vez para bajarlo.")
        weights.mark(folder, rel)
    worker.emit(event="result", model=name, megabytes=weights.megabytes(name))


def _wav(path, seconds, start=0.0):
    """El audio a 48 kHz y en estereo, justo del largo pedido."""
    import numpy as np

    from surge_voice.audio_io import read_wav

    from .engine import HOP, RATE, frames_of

    x, rate = read_wav(path)
    if rate != RATE:
        raise ValueError("La base tiene que venir a 48 kHz.")
    x = np.atleast_2d(x.T if x.ndim == 2 else x).astype(np.float32)
    x = np.repeat(x, 2, 0) if x.shape[0] == 1 else x[:2]
    x, n = x[:, int(start * RATE):], frames_of(seconds) * HOP
    return np.pad(x[:, :n], ((0, 0), (0, max(0, n - x.shape[1]))))


def make(worker, req):
    """Hace la musica pedida, una version por semilla.
    base: {"path", "from", "strength", "follow", "lead"}: la instrumental de SURGE; cuanto se aleja de ella y si ademas se le da su
    partitura, y en cuantos pasos (0: en todos). Con strength 1 se parte de ruido: de la base solo queda lo que diga la partitura.
    part: {"path", "from", "to"}: rehace solo ese trozo de ese audio, que es la version que ya hay. Sin 'base', se guia por lo de alrededor.
    like: un audio al que parecerse en el timbre. write: que la escriba el planificador. fix: con la correccion del programa oficial, que es como se ha
    medido lo que inventa ella; tocando sobre una base, no: sus medidas son sin ella.
    form: [[parte, compases], ...] de la cancion, con los numeros de SURGE, y groove: el audio de su mezcla, que empieza en el uno. Con 'write' y 'bpm', lo que
    escribe el planificador se pone al tempo pedido y, si se le da la forma, con cada parte en su sitio (ver rhythm.py); cada archivo dice lo que se ha hecho ('tempo').
    language: el idioma de la letra ("es") si 'tags' lleva versos que cantar; cada archivo dice entonces donde cae cada uno ('verses')."""
    from surge_voice.audio_io import write_wav_float

    from . import engine as e

    folder, name = req["folder"], req.get("model", "normal")
    base, part, plan = req.get("base"), req.get("part"), bool(req.get("write")) and not req.get("base") and not req.get("part")
    for n in [name] + (["planner"] if plan else []):
        if gone := weights.missing(folder, n):
            raise ValueError("Falta bajar la IA de música (%d archivos)." % len(gone))
        if late := weights.unverified(folder, n):
            raise ValueError("Los archivos de la IA de música han cambiado y no se han comprobado (%s). Repáralos desde «IA de música»." % late[0])
    t0, seconds = time.time(), float(req["seconds"])
    if not e.SHORTEST <= seconds <= e.LONGEST:
        raise ValueError("La música tiene que durar entre %d segundos y %d minutos." % (e.SHORTEST, e.LONGEST // 60))
    seeds = [int(s) & 0x7FFFFFFF for s in req.get("seeds") or [1]][:8]
    device, took, last = worker.pick_device(req.get("device", "auto")), {}, [t0]

    def lap(what):
        now = time.time()
        took[what], last[0] = round(now - last[0], 1), now

    with e.quietly():
        import numpy as np
        import torch

        torch.set_grad_enabled(False)
        if threads := int(req.get("threads", 0)):
            torch.set_num_threads(max(1, threads))
        box, length = e.Engine(folder, name, device), e.frames_of(seconds)
        span = None
        if part:
            span = (max(0, int(part["from"] * e.RATE / e.HOP)), min(length, int(np.ceil(part["to"] * e.RATE / e.HOP))))
            if not part.get("path") or span[1] - span[0] < 12:
                raise ValueError("Para rehacer un trozo hace falta el audio y un trozo de medio segundo o más.")
        facts, language = (req.get("bpm", 0), req.get("key", ""), str(req.get("meter", ""))), req.get("language", "")
        lap("start")
        scores = []
        if plan:
            from .planner import write

            written = write(box, req["caption"], req.get("tags", ""), seconds, seeds, *facts, language=language, told=lambda v: _say(worker, "Componiendo", 0.02 + 0.3 * v))
            scores = [box.score(codes=codes) for codes in written]
            lap("write")
        look = None
        if plan and facts[0]:
            from . import rhythm

            beats, pattern = int((facts[2] or "4").split("/")[0]), None
            if req.get("groove"):
                pattern = rhythm.groove(_wav(req["groove"], seconds).mean(0), e.RATE, float(facts[0]), beats)
            look = rhythm.Fit(facts[0], beats, req.get("form") or (), pattern)
        _say(worker, "Leyendo lo que pides", 0.33 if plan else 0.02)
        follow, lead = plan or bool(base and base.get("follow")), max(0, int(base.get("lead", 0))) if base else 0
        ways = ["part" if part else "score" if follow else "make"] + (["make"] if follow and lead and not part else [])
        texts, words = box.read([e.asked(e.ORDER[w], req["caption"], seconds, *facts) for w in ways], req.get("tags", ""), **({"language": language} if language else {}))
        lap("read")
        start = like = old = None
        if base:
            start = box.listen(_wav(base["path"], seconds, float(base.get("from", 0))), lambda v: _say(worker, "Escuchando la base", 0.05 + (0.07 if part else 0.15) * v))
            scores = [box.score(start)] if follow else []
        if part:
            old = box.listen(_wav(part["path"], seconds), lambda v: _say(worker, "Escuchando la que hay", 0.12 + 0.08 * v))
        if req.get("like"):
            like = box.listen(_wav(req["like"], 30))
        lap("listen")
        what, lo = "Tocando" if len(seeds) == 1 else "Tocando %d versiones" % len(seeds), 0.35 if plan else 0.2
        strength, heed = float(base.get("strength", 0.8)) if base else 1.0, [] if language and name == "normal" else None
        pieces = box.compose(texts, words, length, seeds, start if strength < 1 or part else None, strength, span, old, like, scores, lead,
                             lambda v: _say(worker, what, lo + (0.7 - lo) * v), bool(req.get("fix")), **({} if heed is None else {"heed": heed}), **({"look": look} if look else {}))
        lap("play")
        audios = box.play(pieces, lambda v: _say(worker, "Pasándolo a sonido", 0.7 + 0.29 * v))
        lap("sound")
    files, n = [], int(round(seconds * e.RATE))
    os.makedirs(req["out"], exist_ok=True)
    for i, (seed, x) in enumerate(zip(seeds, audios)):
        x = x[:, :n]
        if part:  # fuera del trozo, el audio de antes tal cual: la red lo ha oido, pero no lo devuelve identico
            x = _patch(_wav(part["path"], seconds)[:, :n], x, span[0] * e.HOP, span[1] * e.HOP)
        peak = float(np.abs(x).max()) if x.size else 0.0
        if peak > 0.98 and not part:  # bajarlo entero moveria tambien lo que no se ha rehecho
            x = x * (0.98 / peak)
        path = os.path.join(req["out"], "%s-%d.wav" % (req.get("name", "musica"), seed))
        write_wav_float(path, x.T, e.RATE)
        files.append({"path": path, "seed": seed, "peak": round(peak, 4)})
        if look and i in look.notes:
            files[-1]["tempo"] = look.notes[i]
        if heed:
            from .verses import where

            files[-1]["verses"] = where(heed[i], box.lyrics["ids"], box.lyrics["tok"])
    worker.emit(event="result", files=files, model=name, device=device, seconds=round(n / e.RATE, 3), took=round(time.time() - t0, 1), stages=took)


def _patch(old, new, a, b, fade=1920):
    """Une el trozo nuevo con lo de alrededor en 40 ms."""
    import numpy as np

    out, n = old.copy(), old.shape[1]
    b = min(b, n)
    out[:, a:b] = new[:, a:b]
    ramp = np.linspace(0, 1, fade, dtype=np.float32)
    if a >= fade:
        out[:, a - fade:a] = old[:, a - fade:a] * np.cos(ramp * np.pi / 2) + new[:, a - fade:a] * np.sin(ramp * np.pi / 2)
    if b + fade <= n:
        out[:, b:b + fade] = new[:, b:b + fade] * np.cos(ramp * np.pi / 2) + old[:, b:b + fade] * np.sin(ramp * np.pi / 2)
    return out


COMMANDS = {"check": check, "get": get, "make": make}
