"""SURGE VOICE LAB - proceso trabajador (RICJURAM STUDIOS).

Uso: python -I voice_worker.py <orden> <peticion.json>
Ordenes: hw, check, fetch-base, inspect, pitch, convert, dataset, train, export, separate.
Escribe una linea JSON por evento en la salida estandar:
  {"event": "progress", "stage": "...", "value": 0..1}
  {"event": "result", ...}
  {"event": "error", "message": "..."}
Solo usan la red fetch-base, train (la primera vez, para bajar los
modelos preentrenados de esa frecuencia) y separate (la primera vez, para
bajar el modelo de separacion oficial de Meta), tambien cuando los lanza auto,
siempre con archivos fijados por huella SHA-256; links-info y links-get, que visitan los enlaces que pega la
persona usuaria; y links-check, solo si se le pide buscar una version nueva en
pypi.org. Nunca se envia audio a ningun sitio.
Las ordenes de audio desde enlaces (links-check, links-info, links-get,
links-clean y media-decode) estan en surge_voice/commands_links.py; auto y
clean, que limpian la voz y la entrenan solas, en surge_voice/commands_auto.py;
y sing, sing-check y sing-get, que cantan una letra con la voz entrenada, en
surge_voice/commands_sing.py (sing-get baja la voz guia, tambien por huella).
"""
import json
import os
import sys
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from surge_voice import commands_auto, commands_links, commands_sing  # noqa: E402  (solo biblioteca estandar: no retrasan el arranque)
from surge_voice.autobase import replace  # noqa: E402

BASE_FILES = {
    "hubert_base.pt": {
        "url": "https://huggingface.co/lj1995/VoiceConversionWebUI/resolve/e6d0c1a17da07c33557852f9dfa2bd44cc75737d/hubert_base.pt",
        "sha256": "f54b40fd2802423a5643779c4861af1e9ee9c1564dc9d32f54f20b5ffba7db96",
        "size": 189507909,
    },
    "rmvpe.pt": {
        "url": "https://huggingface.co/lj1995/VoiceConversionWebUI/resolve/e6d0c1a17da07c33557852f9dfa2bd44cc75737d/rmvpe.pt",
        "sha256": "6d62215f4306e3ca278246188607209f09af3dc77ed4232efdd069798c4ec193",
        "size": 181184272,
    },
}
HUBERT_TENSORS = "hubert_base.tensors.pt"
_PRE = "https://huggingface.co/lj1995/VoiceConversionWebUI/resolve/e6d0c1a17da07c33557852f9dfa2bd44cc75737d/pretrained_v2/"
PRETRAINED = {
    "32k": {"G": ("f0G32k.pth", "2332611297b8d88c7436de8f17ef5f07a2119353e962cd93cda5806d59a1133d", 73950049),
            "D": ("f0D32k.pth", "bd7134e7793674c85474d5145d2d982e3c5d8124fc7bb6c20f710ed65808fa8a", 142875703)},
    "40k": {"G": ("f0G40k.pth", "3b2c44035e782c4b14ddc0bede9e2f4a724d025cd073f736d4f43708453adfcb", 73106273),
            "D": ("f0D40k.pth", "6b6ab091e70801b28e3f41f335f2fc5f3f35c75b39ae2628d419644ec2b0fa09", 142875703)},
    "48k": {"G": ("f0G48k.pth", "b5d51f589cc3632d4eae36a315b4179397695042edc01d15312e1bddc2b764a4", 75465569),
            "D": ("f0D48k.pth", "2269b73c7a4cf34da09aea99274dabf99b2ddb8a42cbfb065fb3c0aa9a2fc748", 142875703)},
}
APP = "SURGE STUDIO AI"


def emit(**kw):
    sys.stdout.write(json.dumps(kw) + "\n")
    sys.stdout.flush()


def progress(stage, value):
    emit(event="progress", stage=stage, value=round(float(value), 4))


def cuda_arch_supported(major, minor, arch_flags):
    """True si el PyTorch instalado trae codigo para una GPU de capacidad major.minor.
    sm_XY sirve para la misma generacion (X) con Y <= minor; compute_XY (PTX) sirve para cualquier GPU >= XY."""
    cap = major * 10 + minor
    for f in arch_flags:
        kind, _, num = f.partition("_")
        if not num.isdigit():
            continue
        n = int(num)
        if kind == "sm" and n // 10 == major and n % 10 <= minor:
            return True
        if kind == "compute" and n <= cap:
            return True
    return False


def _arch_flags():
    import torch

    try:
        return list(torch.cuda.get_arch_list()) or torch._C._cuda_getArchFlags().split()
    except Exception:
        return []


def _min_capability(flags):
    caps = [int(f.partition("_")[2]) for f in flags if f.partition("_")[2].isdigit()]
    return "%d.%d" % divmod(min(caps), 10) if caps else None


def gpu_supported():
    """(soportada, mensaje). Con una GPU demasiado antigua para este PyTorch, CUDA fallaria al primer calculo."""
    import torch

    p = torch.cuda.get_device_properties(0)
    flags = _arch_flags()
    if not flags or cuda_arch_supported(p.major, p.minor, flags):
        return True, ""
    return False, ("La GPU %s (capacidad CUDA %d.%d) es demasiado antigua para el motor GPU instalado "
                   "(necesita %s o superior)." % (p.name, p.major, p.minor, _min_capability(flags)))


def pick_device(pref):
    """auto: GPU si la hay, si no CPU. cuda: la GPU o un error claro (nunca se cambia a CPU sin decirlo)."""
    import torch

    if pref in ("auto", "cuda") and torch.cuda.is_available():
        ok, why = gpu_supported()
        if ok:
            return "cuda"
        if pref == "cuda":
            raise ValueError(why + " Elige CPU.")
        notice(why + " Se usa la CPU.")
        return "cpu"
    if pref == "cuda":
        if torch.version.cuda is None:
            raise ValueError("Se pidió la GPU, pero el motor instalado es el de CPU. Instala el motor GPU (NVIDIA) "
                             "desde Voice Lab o elige CPU.")
        raise ValueError("Se pidió la GPU, pero PyTorch no encuentra una GPU NVIDIA utilizable (revisa el driver). "
                         "Elige CPU o Automático.")
    if pref in ("auto", "mps") and getattr(torch.backends, "mps", None) and torch.backends.mps.is_available():
        return "mps"
    if pref == "auto" and torch.version.cuda and nvidia_driver():  # hay tarjeta y motor para ella, y aun asi no se puede usar
        notice("Tu tarjeta NVIDIA no se puede usar con el controlador que tienes puesto, así que se usa el procesador, que tarda mucho más. "
               "Actualiza el controlador en nvidia.com, reinicia el ordenador y dale a seguir: lo hecho no se pierde.")
    return "cpu"


def notice(message):
    emit(event="notice", message=message)


def _has_music(audio, sr):
    """Una cancion entera en vez de la voz sola. Se mira medio minuto del centro: basta, y no retrasa una conversion corta."""
    from surge_voice.clean import music_in_pauses

    x = audio.mean(axis=1) if audio.ndim == 2 else audio
    half = int(15 * sr)
    mid = len(x) // 2
    try:
        # Mas exigente que al limpiar: la voz ya separada de una cancion, con su reverb y su delay, no puede saltar (12 de 18 lo hacian).
        return music_in_pauses(x[max(0, mid - half) : mid + half].astype("float64"), sr, limit=-22.0)
    except Exception:  # noqa: BLE001 - es solo un aviso
        return False


def nvidia_driver():
    """Version del driver NVIDIA con nvidia-smi (herramienta del propio driver). None si no esta."""
    import shutil
    import subprocess

    exe = shutil.which("nvidia-smi")
    if not exe:
        return None
    try:
        out = subprocess.run([exe, "--query-gpu=driver_version", "--format=csv,noheader"], capture_output=True,
                             text=True, timeout=5, check=False)
        line = (out.stdout or "").strip().splitlines()
        return line[0].strip() if line else None
    except Exception:
        return None


def recommend_batch(vram_mb):
    """Tamano de lote orientativo para entrenar segun la VRAM (MB). Con la CPU, 4."""
    if not vram_mb:
        return 4
    for limit, b in ((4096, 2), (6144, 4), (8192, 6), (12288, 8), (16384, 12)):
        if vram_mb < limit:
            return b
    return 16


def gpu_info():
    """Datos reales de la GPU segun PyTorch (nada inventado: sin GPU -> available False)."""
    import torch

    info = {"available": bool(torch.cuda.is_available()), "build_cuda": torch.version.cuda,
            "torch": torch.__version__}
    if not info["available"]:
        return info
    p = torch.cuda.get_device_properties(0)
    info.update(count=torch.cuda.device_count(), name=p.name, capability="%d.%d" % (p.major, p.minor),
                vram_total_mb=int(p.total_memory // 2**20), bf16=p.major >= 8)  # de verdad: is_bf16_supported() cuenta tambien las que lo imitan
    ok, why = gpu_supported()
    info["supported"] = ok
    if not ok:
        info["unsupported_reason"] = why
    try:
        free, _total = torch.cuda.mem_get_info(0)
        info["vram_free_mb"] = int(free // 2**20)
    except Exception:
        pass
    drv = nvidia_driver()
    if drv:
        info["driver"] = drv
    info["recommended_batch"] = recommend_batch(info.get("vram_free_mb") or info["vram_total_mb"])
    return info


def apply_gpu_limits(req, device):
    """Reserva de VRAM: la app puede pedir usar como maximo una fraccion (deja sitio al resto del equipo)."""
    import torch

    f = float(req.get("vram_fraction", 0) or 0)
    if device == "cuda" and 0.1 <= f < 1.0:
        torch.cuda.set_per_process_memory_fraction(f, 0)


def is_oom(e):
    from surge_voice.trainer import is_oom as _is_oom

    return _is_oom(e)


def cmd_hw(req):
    import platform

    out = {"python": sys.version.split()[0], "os": platform.system(), "machine": platform.machine(),
           "cpu_threads": os.cpu_count() or 0, "gpu": gpu_info()}
    emit(event="result", **out)


def base_status(base_dir):
    hub = os.path.join(base_dir, HUBERT_TENSORS)
    rm = os.path.join(base_dir, "rmvpe.pt")
    ok_h = os.path.isfile(hub)
    ok_r = os.path.isfile(rm) and os.path.getsize(rm) == BASE_FILES["rmvpe.pt"]["size"]
    return {"hubert": ok_h, "rmvpe": ok_r, "ready": ok_h and ok_r}


def cmd_check(req):
    import numpy
    import scipy
    import torch

    out = {
        "python": sys.version.split()[0],
        "torch": torch.__version__,
        "numpy": numpy.__version__,
        "scipy": scipy.__version__,
        "cuda": bool(torch.cuda.is_available()),
        "device": pick_device("auto"),
        "base": base_status(req["base_dir"]),
    }
    try:
        import faiss

        out["faiss"] = getattr(faiss, "__version__", "instalado")
    except Exception:
        out["faiss"] = None
    out["build_cuda"] = torch.version.cuda
    if out["cuda"]:
        g = gpu_info()
        out["gpu"] = {"name": g["name"], "vram_mb": g["vram_total_mb"], "capability": g["capability"],
                      "bf16": g["bf16"]}
    emit(event="result", **out)


def download(url, dest, size, sha, label, lo, hi):
    import hashlib
    import urllib.request

    part = dest + ".part"
    h = hashlib.sha256()
    done = 0
    req = urllib.request.Request(url, headers={"User-Agent": "SURGE-STUDIO-AI"})
    with urllib.request.urlopen(req, timeout=60) as r, open(part, "wb") as f:
        last = 0.0
        while True:
            b = r.read(1 << 20)
            if not b:
                break
            f.write(b)
            h.update(b)
            done += len(b)
            now = time.time()
            if now - last > 0.25:
                last = now
                progress("Descargando %s (%d de %d MB)" % (label, done >> 20, size >> 20), lo + (hi - lo) * min(1.0, done / max(1, size)))
    if h.hexdigest() != sha:
        os.remove(part)
        raise ValueError("La huella SHA-256 de %s no coincide: descarga dañada o archivo distinto del oficial." % label)
    replace(part, dest)


def cmd_fetch_base(req):
    import torch

    from surge_voice.safe_load import load_pinned_fairseq_state, sha256_file

    base = req["base_dir"]
    os.makedirs(base, exist_ok=True)
    spec_h, spec_r = BASE_FILES["hubert_base.pt"], BASE_FILES["rmvpe.pt"]
    rm = os.path.join(base, "rmvpe.pt")
    if not (os.path.isfile(rm) and sha256_file(rm) == spec_r["sha256"]):
        download(spec_r["url"], rm, spec_r["size"], spec_r["sha256"], "el detector de tono", 0.0, 0.48)
    hub_t = os.path.join(base, HUBERT_TENSORS)
    if not os.path.isfile(hub_t):
        hub = os.path.join(base, "hubert_base.pt")
        if not (os.path.isfile(hub) and sha256_file(hub) == spec_h["sha256"]):
            download(spec_h["url"], hub, spec_h["size"], spec_h["sha256"], "el motor de voz", 0.48, 0.96)
        progress("Preparando el motor de voz", 0.97)
        sd = load_pinned_fairseq_state(hub, spec_h["sha256"])
        torch.save(sd, hub_t + ".tmp")
        replace(hub_t + ".tmp", hub_t)
        os.remove(hub)
    # Comprobacion final: los dos se cargan sin codigo.
    torch.load(rm, map_location="cpu", weights_only=True)
    torch.load(hub_t, map_location="cpu", weights_only=True)
    progress("Listo", 1.0)
    emit(event="result", base=base_status(base))


def load_voice_model(path):
    """Devuelve (modelo, info, indice_incluido|None, manifiesto|None)."""
    from surge_voice.safe_load import load_weights_only
    from surge_voice.synth import load_rvc_model

    if path.lower().endswith(".surgevoice"):
        from surge_voice.surgevoice import index_from_bytes, read_surgevoice

        ckpt, man, idx = read_surgevoice(path)
        model, info = load_rvc_model(ckpt)
        return model, info, (index_from_bytes(idx) if idx else None), man
    try:
        ckpt = load_weights_only(path)
    except Exception as e:
        raise ValueError("No se pudo leer el modelo de forma segura (puede contener código o estar dañado): %s" % str(e).split("\n")[0][:200])
    model, info = load_rvc_model(ckpt)
    return model, info, None, None


def _index_info(ix, version):
    want = 768 if version == "v2" else 256
    return {"vectors": int(ix.ntotal), "dim": int(ix.d), "compatible": ix.d == want}


def cmd_inspect(req):
    model, info, emb_index, man = load_voice_model(req["model"])
    params = sum(p.numel() for p in model.parameters())
    info["parameters"] = int(params)
    if man is not None:
        info["surgevoice"] = {k: man.get(k) for k in ("name", "creator", "created_at", "app", "consent", "training")}
        for k in ("range", "manner"):
            if man.get(k):
                info[k] = man[k]
    if emb_index is not None:
        info["index"] = _index_info(emb_index, info["version"])
        info["index"]["embedded"] = True
    idx = req.get("index") or ""
    if idx and emb_index is None:
        try:
            from surge_voice.surgevoice import read_index_file

            info["index"] = _index_info(read_index_file(idx), info["version"])
        except Exception as e:
            info["index"] = {"error": str(e)[:200]}
    emit(event="result", **info)


def _natural(r):
    """Ajustes del modo natural, o None para el modo clasico (identico a RVC)."""
    if r.get("mode", "natural") == "classic":
        return None
    return {k: float(r[k]) for k in ("consonants", "syllables", "noise", "turns") if r.get(k) is not None}


def _voice_range(req, man):
    r = req.get("voice_range") or (man or {}).get("range")
    if not isinstance(r, dict) or not all(isinstance(r.get(k), (int, float)) and 20 < r[k] < 3000 for k in ("low", "mid", "high")):
        return None
    return r


def _shift(value, takes, voice, conv):
    """Semitonos pedidos; con "auto" (octavas) o "auto_free" (semitonos) se decide una sola vez para todas las tomas,
    asi una pista entera queda en el mismo registro."""
    import numpy as np

    from surge_voice.natural import best_shift

    if value not in ("auto", "auto_free"):
        return float(value)
    if not voice:
        return 0.0
    return float(best_shift(np.concatenate([conv.sung(t) for t in takes]), voice, 12 if value == "auto" else 1))


def cmd_pitch(req):
    """En que registro esta una toma y cuanto habria que moverla para una voz. Rapido: no carga el modelo de voz."""
    import numpy as np

    from surge_voice.audio_io import read_wav
    from surge_voice.natural import best_shift, pitch_range
    from surge_voice.pipeline import Converter
    from surge_voice.surgevoice import read_manifest

    _threads(req)
    device = pick_device(req.get("device", "auto"))
    model = req.get("model") or ""
    voice = _voice_range(req, read_manifest(model) if model.lower().endswith(".surgevoice") else None)
    progress("Escuchando la entonación", 0.0)
    conv = Converter(None, _load_base(req["base_dir"], device, hubert=False)[1], device)
    paths = req.get("inputs") or [req["input"]]
    sung = []
    for i, path in enumerate(paths):
        audio, sr = read_wav(path)
        sung.append(conv.sung(conv.prepare(audio, sr, True, {}, lambda v: progress("Escuchando la entonación", (i + v) / len(paths)))))
    f0 = np.concatenate(sung)
    emit(event="result", take_range=pitch_range(f0), voice_range=voice, voiced_seconds=round(float((f0 > 0).sum()) / 100, 2),
         auto=best_shift(f0, voice, 12) if voice else None, auto_free=best_shift(f0, voice, 1) if voice else None)


def cmd_convert(req):
    """Convierte una toma (`input`, `output`) o varias (`items`: lista de {input, output, ...}). En `items` cada una puede
    llevar sus propios ajustes: sirve para una pista entera o para comparar varias formas de convertir la misma frase."""
    import numpy as np
    import torch

    from surge_voice.audio_io import read_wav, write_wav_float
    from surge_voice.hubert import HubertBase
    from surge_voice.natural import pitch_range
    from surge_voice.pipeline import Converter, Index
    from surge_voice.rmvpe import RMVPE

    t0 = time.time()
    base = req["base_dir"]
    st = base_status(base)
    if not st["ready"]:
        raise ValueError("Faltan los modelos base. Instala el motor de Voice Lab.")
    items = [dict(req, **it) for it in req["items"]] if req.get("items") else [req]
    threads = int(req.get("threads", 0))
    if threads > 0:
        torch.set_num_threads(threads)
    device = pick_device(req.get("device", "auto"))
    progress("Cargando el modelo de voz", 0.0)
    synth, info, emb_index, man = load_voice_model(req["model"])
    index = None
    if any(float(r.get("index_rate", 0)) > 0 for r in items):
        if emb_index is not None:
            index = Index(index=emb_index)
        elif req.get("index"):
            index = Index(req["index"])
    if index is not None:
        want = 768 if info["version"] == "v2" else 256
        if index.dim != want:
            raise ValueError("El índice es de %d dimensiones y el modelo necesita %d." % (index.dim, want))
    progress("Cargando el motor de voz", 0.01)
    hub = HubertBase()
    hub.load_state_dict(HubertBase.remap(torch.load(os.path.join(base, HUBERT_TENSORS), map_location="cpu", weights_only=True)))
    hub.eval()

    def place(dev):
        """Los modelos, donde se va a calcular. Devuelve el que escucha la entonación."""
        apply_gpu_limits(req, dev)
        synth.to(dev)
        hub.to(dev)
        return RMVPE(torch.load(os.path.join(base, "rmvpe.pt"), map_location="cpu", weights_only=True), dev) if info["f0"] else None

    def can_do_without(e):
        return device == "cuda" and is_oom(e) and req.get("cpu_fallback", True)

    def to_cpu(why):
        import gc

        gc.collect()
        torch.cuda.empty_cache()
        notice(why)
        return "cpu", place("cpu")

    rm, fits = None, True
    try:
        rm = place(device)
    except Exception as e:  # noqa: BLE001
        if not can_do_without(e):
            raise
        fits = False
    if not fits:  # fuera del except: dentro, el propio error sujeta la memoria de la gráfica
        device, rm = to_cpu("La GPU no tiene sitio para la voz; se convierte con la CPU (más lenta).")
    voice = _voice_range(req, man)
    if info["f0"] and not voice and any(r.get("transpose") in ("auto", "auto_free") for r in items):
        notice("Este modelo no dice en qué registro se entrenó: no se cambia el tono. Puedes ajustarlo a mano.")
    done, warned = [], []
    total = float(sum(_wav_seconds(r["input"]) for r in items)) or 1.0

    def run_on(dev):
        conv = Converter(hub, rm, dev)
        conv.notice = notice
        takes, before = [], 0.0
        for r in items:  # primero se escuchan todas; el tono automatico se decide con el conjunto
            key = (r["input"], _natural(r) is not None)
            old = next((t for t in takes if t["key"] == key), None)
            if old is None:
                audio, sr = read_wav(r["input"])
                sec = len(audio) / sr
                if sec > 20.0 and not warned and _has_music(audio, sr):
                    warned.append(1)
                    notice("Esta toma parece llevar música debajo, y así la voz sale mal. Sepárala antes: clic derecho en el clip, «Separar pistas», "
                           "y convierte solo la voz.")
                old = conv.prepare(audio, sr, info["f0"], _natural(r),
                                   lambda v: progress("Escuchando la entonación", 0.02 + 0.23 * (before + v * sec) / total))
                old["key"] = key
                before += sec
            takes.append(old)
        before = 0.0
        for i, r in enumerate(items[len(done):], len(done)):
            sec, seen = len(takes[i]["audio"]) / takes[i]["sr"], {id(t): t for t in takes}
            shift = _shift(r.get("transpose", 0), list(seen.values()), voice, conv) if info["f0"] else 0.0
            out_sr = int(r.get("out_sr", 48000))

            def say(stage, v, what="Convirtiendo %d de %d" % (i + 1, len(items)) if len(items) > 1 else None):
                progress(what or stage, 0.25 + 0.75 * min(1.0, (before + v * sec) / total))

            say("Convirtiendo la voz", 0.0)
            out = conv.render(takes[i], synth, info["version"], out_sr, shift, index, float(r.get("index_rate", 0)),
                              float(r.get("protect", 0.33)), float(r.get("rms_mix", 0.25)), int(r.get("speaker", 0)),
                              int(r.get("seed", 0)), say, None, _natural(r))
            before += sec
            write_wav_float(r["output"], out, out_sr)
            done.append({"output": r["output"], "frames": int(len(out)), "sample_rate": out_sr, "transpose": shift,
                         "peak": float(np.max(np.abs(out))) if len(out) else 0.0, "input_seconds": round(sec, 3),
                         "take_range": pitch_range(conv.sung(takes[i])) if info["f0"] else None})
            if len(items) > 1:
                emit(event="item", index=i, count=len(items), **done[-1])

    fits = True
    try:
        run_on(device)
    except Exception as e:  # noqa: BLE001
        # Sin memoria en la GPU: un unico reintento en la CPU, avisando (nunca en bucle). Lo ya convertido se conserva.
        if not can_do_without(e):
            raise
        fits = False
    if not fits:
        device, rm = to_cpu("La GPU se quedó sin memoria; se repite la conversión en la CPU (más lenta).")
        run_on(device)
    extra = {"items": done} if req.get("items") else {}
    first = dict(done[0], input_seconds=round(sum(d["input_seconds"] for d in done), 3))
    emit(event="result", seconds=round(time.time() - t0, 2), device=device, model=info, voice_range=voice, **first, **extra)


def _wav_seconds(path):
    from surge_voice.audio_io import wav_info

    rate, frames = wav_info(path)
    return frames / rate


def _load_base(base, device, need_rmvpe=True, hubert=True):
    import torch

    from surge_voice.hubert import HubertBase
    from surge_voice.rmvpe import RMVPE

    if not base_status(base)["ready"]:
        raise ValueError("Faltan los modelos base. Instala el motor de Voice Lab.")
    hub = None
    if hubert:
        hub = HubertBase()
        hub.load_state_dict(HubertBase.remap(torch.load(os.path.join(base, HUBERT_TENSORS), map_location="cpu", weights_only=True)))
        hub.eval().to(device)
    rm = RMVPE(torch.load(os.path.join(base, "rmvpe.pt"), map_location="cpu", weights_only=True), device) if need_rmvpe else None
    return hub, rm


def _threads(req):
    import torch

    n = int(req.get("threads", 0))
    if n > 0:
        torch.set_num_threads(n)


def _run_subdir(run_dir, name):
    d = os.path.join(run_dir, name)
    if os.path.basename(os.path.normpath(d)) != name:
        raise ValueError("Carpeta de entrenamiento no válida.")
    return d


def cmd_dataset(req):
    import shutil

    from surge_voice import dataset as dsm
    from surge_voice.train_model import CONFIGS

    t0 = time.time()
    run_dir = req["run_dir"]
    sr_name = req.get("sample_rate", "40k")
    if sr_name not in CONFIGS:
        raise ValueError("Frecuencia no admitida: %s" % sr_name)
    _threads(req)
    device = pick_device(req.get("device", "auto"))
    ds_dir = _run_subdir(run_dir, "dataset")
    if os.path.isdir(ds_dir):
        shutil.rmtree(ds_dir)
    ck = os.path.join(_run_subdir(run_dir, "checkpoints"), "latest.pt")
    if os.path.isfile(ck):
        os.remove(ck)
    os.makedirs(ds_dir)
    ids, rep = dsm.prepare_audio(req["inputs"], CONFIGS[sr_name]["sr"], ds_dir,
                                 lambda v: progress("Limpiando y cortando el audio", 0.25 * v))
    if not ids:
        raise ValueError("No queda audio útil: revisa que haya voz (no solo silencio) y que no esté saturada.")
    progress("Cargando el motor de voz", 0.25)
    hub, rm = _load_base(req["base_dir"], device)
    natural = req.get("mode", "natural") != "classic"
    train, val = dsm.split_ids(ids)
    quiet = dsm.add_silence(ds_dir, train, CONFIGS[sr_name]["sr"]) if natural else []
    dsm.extract_features(ds_dir, ids + quiet, hub, rm, device, lambda st, v: progress(st, 0.25 + 0.75 * v), natural=natural)
    rep["train_pieces"], rep["val_pieces"], rep["silence_pieces"] = len(train), len(val), len(quiet)
    rep["range"] = dsm.voice_range(ds_dir, ids)
    train = train + quiet
    rep["seconds"] = round(time.time() - t0, 2)
    dsm.write_filelist(ds_dir, sr_name, train, val, rep)
    progress("Listo", 1.0)
    emit(event="result", **rep)


def ensure_pretrained(base, sr_name):
    import torch

    from surge_voice.safe_load import sha256_file

    d = os.path.join(base, "pretrained_v2")
    os.makedirs(d, exist_ok=True)
    out = {}
    for i, key in enumerate(("G", "D")):
        fname, sha, size = PRETRAINED[sr_name][key]
        path = os.path.join(d, fname)
        if not (os.path.isfile(path) and os.path.getsize(path) == size and sha256_file(path) == sha):
            label = "modelo preentrenado %s %s" % ("generador" if key == "G" else "discriminador", sr_name)
            download(_PRE + fname, path, size, sha, label, 0.5 * i, 0.5 * (i + 1))
        ck = torch.load(path, map_location="cpu", weights_only=True)
        out[key] = ck["model"]
    return out


def cmd_train(req):
    from surge_voice import trainer
    from surge_voice.dataset import read_filelist

    _threads(req)
    device = pick_device(req.get("device", "auto"))
    apply_gpu_limits(req, device)
    req = dict(req, device=device, on_notice=notice, natural=req.get("mode", "natural") != "classic")
    run_dir = req["run_dir"]
    fl = read_filelist(_run_subdir(run_dir, "dataset"))
    ck = os.path.join(_run_subdir(run_dir, "checkpoints"), trainer.CKPT)
    emit(event="progress", stage="Preparando el entrenamiento", value=0.0, device=device)
    pre = None
    if not (req.get("resume") and os.path.isfile(ck)) and not req.get("config"):
        pre = ensure_pretrained(req["base_dir"], fl["sample_rate"])

    def on_step(epoch, epochs, step, steps, gstep, losses, sec):
        emit(event="step", epoch=epoch, epochs=epochs, step=step, steps=steps, global_step=gstep,
             sec_per_step=round(sec, 3), **{k: round(v, 4) for k, v in losses.items()})

    def on_epoch(entry):
        extra = {"preview": os.path.join(run_dir, "checkpoints", trainer.PREVIEW)} if entry.get("best") else {}
        emit(event="epoch", **entry, **extra)

    status = trainer.run(req, on_step, on_epoch, pretrained=pre)
    emit(event="result", status=status, device=device)


def _manner(run_dir, ds_dir, fl, must=False):
    """Cómo canta esa persona, medido en las mismas frases con las que se ha entrenado. Si algo falla, la voz se guarda igual: canta con las
    reglas de siempre. must: era lo único que se pedía, y entonces la voz no se toca y se dice qué ha pasado."""
    from surge_voice import manner

    progress("Aprendiendo su manera de cantar", 0.05)
    try:
        where, pulses = manner.places(run_dir, fl.get("report") or {})
        return manner.told(manner.measure(manner.takes_of(ds_dir, fl["train"] + fl["val"], where), pulses))
    except Exception as e:  # noqa: BLE001
        if must:
            raise
        print("manner: %r" % e, file=sys.stderr, flush=True)
        return None  # ha fallado: no es que no haya nada que medir


def cmd_manner(req):
    """El perfil de canto de unas grabaciones sueltas, para enseñarle a una voz ya entrenada cómo canta su dueño: {"inputs", "base_dir"}. No hay que
    entrenar nada: basta con el tono."""
    from surge_voice import manner
    from surge_voice.audio_io import read_wav
    from surge_voice.pipeline import Converter, resample

    _threads(req)
    device = pick_device(req.get("device", "auto"))
    conv, takes = Converter(None, _load_base(req["base_dir"], device, hubert=False)[1], device), []
    for i, path in enumerate(req["inputs"]):
        audio, sr = read_wav(path)
        audio = audio.mean(axis=1) if audio.ndim == 2 else audio
        take = conv.prepare(audio, sr, True, {}, lambda v, i=i: progress("Escuchando cómo canta", (i + v) / len(req["inputs"])))
        takes.append({"x": resample(audio, sr, 16000), "f0": conv.sung(take), "src": i})
    emit(event="result", manner=manner.told(manner.measure(takes)))


def cmd_export(req):
    import datetime

    import numpy as np
    import torch

    from surge_voice import trainer
    from surge_voice.dataset import QUIET, read_filelist, voice_range
    from surge_voice.surgevoice import build_index, index_to_bytes, write_index_file, write_surgevoice
    from surge_voice.train_model import CONFIGS

    run_dir = req["run_dir"]
    ds_dir = _run_subdir(run_dir, "dataset")
    fl = read_filelist(ds_dir)
    sr_name = fl["sample_rate"]
    how = _manner(run_dir, ds_dir, fl, req.get("must") == "manner")  # lo primero: después la memoria está ocupada con el índice
    progress("Leyendo el punto de control", 0.3)
    ck = trainer.load_checkpoint_weights(run_dir)
    best = None if req.get("which") == "last" else trainer.load_best(run_dir)
    weights = {k: v.half() if v.is_floating_point() else v for k, v in (best or ck)["G"].items() if not k.startswith("enc_q.")}
    cfg = list(ck["config"])
    made = {k: (ck.get("recipe") or {}).get(k) for k in ("line", "clean")}  # al convertir hay que hacer lo mismo que al entrenar
    made = {k: v for k, v in made.items() if v}
    hist = ck["state"]["history"]
    epochs_done = ck["state"]["epoch"] - 1
    name = str(req["name"])[:80]
    progress("Creando el índice", 0.35)
    feats = [np.load(os.path.join(ds_dir, "3_feature768", pid + ".npy"), allow_pickle=False) 
             for pid in fl["train"] + fl["val"] if not pid.startswith(QUIET)]
    index, n_ivf = build_index(np.concatenate(feats, 0))
    del feats
    ib = index_to_bytes(index)
    progress("Guardando el modelo", 0.7)
    info = "%s - %d épocas - SURGE STUDIO AI" % (name, epochs_done)
    sr_int = CONFIGS[sr_name]["sr"] if sr_name in CONFIGS else int(cfg[-1])
    exp = req.get("export_dir") or ""
    pth = idx_path = ""
    if exp:
        os.makedirs(exp, exist_ok=True)
        safe = "".join(c for c in name if c.isalnum() or c in " -_") or "modelo"
        pth = os.path.join(exp, safe + ".pth")
        torch.save({"weight": weights, "config": cfg, "info": info, "sr": sr_name, "f0": 1, "version": "v2", **made}, pth + ".tmp")
        replace(pth + ".tmp", pth)
        idx_path = os.path.join(exp, "added_IVF%d_Flat_nprobe_1_%s_v2.index" % (n_ivf, safe))
        write_index_file(idx_path, index)
    last = hist[-1] if hist else {}
    rep = fl.get("report", {})
    manifest = {
        "name": name,
        "creator": str(req.get("creator", ""))[:120],
        "created_at": datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0).isoformat(),
        "app": "%s %s" % (APP, req.get("app_version", "")),
        "consent": req.get("consent") or {},
        "rvc": {"version": "v2", "f0": True, "sample_rate": sr_int, "sr": sr_name, "config": cfg, **made},
        "range": voice_range(ds_dir, fl["train"] + fl["val"]),
        "manner": how,
        "training": {
            "epochs": epochs_done,
            "steps": ck["state"]["global_step"],
            "batch_size": ck.get("batch_size"),
            "dataset_seconds": rep.get("kept_seconds"),
            "train_pieces": len(fl["train"]),
            "val_pieces": len(fl["val"]),
            "last_epoch": last,
            "best_epoch": best["epoch"] if best else None,
        },
    }
    write_surgevoice(req["output"], weights, manifest, ib)
    progress("Listo", 1.0)
    emit(event="result", output=req["output"], pth=pth, index=idx_path, vectors=int(index.ntotal), n_ivf=int(n_ivf),
         epochs=epochs_done, best_epoch=best["epoch"] if best else None, range=manifest["range"],
         bytes=os.path.getsize(req["output"]), **({} if how is None else {"manner": how.get("words") or []}))


def cmd_separate(req):
    """Separa un WAV en pistas: {"input", "out_dir", "base_name", "mode": "4"|"2",
    "model_dir", "device"}. El modelo se baja la primera vez (huella fijada)."""
    import numpy as np
    import torch

    from surge_voice.audio_io import read_wav, write_wav_float
    from surge_voice.safe_load import sha256_file
    from surge_voice import roformer
    from surge_voice.stems import MODELS, STEM_NAMES, load_model, separate

    # Para voz y acompañamiento, el separador bueno si ya esta bajado: lo trae entrenar una voz.
    best = req.get("mode") == "2" and req.get("separator") == "best" and roformer.ready(req["model_dir"], "voz")
    if not best:
        spec = MODELS["htdemucs"]
        if len(str(spec.get("sha256", ""))) != 64 or int(spec.get("size", 0)) <= 0:
            raise RuntimeError("El modelo de separación no tiene huella fijada en esta versión")
        os.makedirs(req["model_dir"], exist_ok=True)
        path = os.path.join(req["model_dir"], spec["file"])
        if not (os.path.isfile(path) and os.path.getsize(path) == spec["size"] and sha256_file(path) == spec["sha256"]):
            download(spec["url"], path, spec["size"], spec["sha256"], "modelo de separación (HTDemucs)", 0.0, 0.25)
    progress("Cargando el modelo", 0.26)
    device = pick_device(req.get("device", "auto"))
    torch.set_num_threads(max(1, min(8, os.cpu_count() or 1)))
    model = roformer.load(req["model_dir"], "voz") if best else load_model(path, spec["sha256"])
    x, sr = read_wav(req["input"])
    wav = np.ascontiguousarray(x.T)
    progress("Separando", 0.3)
    apply_gpu_limits(req, device)

    def run_on(dev):
        told = lambda f: progress("Separando (%d %%)" % int(f * 100), 0.3 + 0.65 * f)
        if best:
            voc = roformer.separate(model, wav, sr, device=dev, progress=told)
            voc = voc if len(wav) == 2 else voc.mean(axis=0, keepdims=True)
            return {"vocals": voc, "other": wav - voc}  # las dos partes suman exactamente la cancion
        return separate(model, wav, sr, device=dev, progress=told)

    try:
        stems = run_on(device)
    except Exception as e:  # noqa: BLE001
        if device != "cuda" or not is_oom(e) or not req.get("cpu_fallback", True):
            raise
        import gc

        gc.collect()
        torch.cuda.empty_cache()
        notice("La GPU se quedó sin memoria; se repite la separación en la CPU (más lenta).")
        device = "cpu"
        stems = run_on(device)
    out = []
    os.makedirs(req["out_dir"], exist_ok=True)
    base = req.get("base_name") or "Pista"
    if req.get("mode") == "2":
        groups = [("vocals", "Voz", ["vocals"]), ("accompaniment", "Acompanamiento",
                                                  [k for k in stems if k != "vocals"])]
    else:
        groups = [(k, STEM_NAMES.get(k, k), [k]) for k in ("vocals", "drums", "bass", "other") if k in stems]
    for key, label, parts in groups:
        y = sum(stems[k] for k in parts)
        f = os.path.join(req["out_dir"], "%s - %s.wav" % (base, label))
        n = 2
        while os.path.exists(f):
            f = os.path.join(req["out_dir"], "%s - %s (%d).wav" % (base, label, n))
            n += 1
        write_wav_float(f, y.T, sr)
        out.append({"stem": key, "label": label, "path": f, "peak": float(np.abs(y).max()) if y.size else 0.0})
    progress("Listo", 1.0)
    emit(event="result", stems=out, device=device, model="roformer" if best else "htdemucs", samplerate=sr)


COMMANDS = {"hw": cmd_hw, "check": cmd_check, "fetch-base": cmd_fetch_base, "inspect": cmd_inspect, "pitch": cmd_pitch,
            "convert": cmd_convert,
            "dataset": cmd_dataset, "train": cmd_train, "manner": cmd_manner, "export": cmd_export, "separate": cmd_separate}
commands_links.register(COMMANDS, emit)
commands_auto.register(sys.modules[__name__])
commands_sing.register(sys.modules[__name__])


LONG = ("auto", "dataset", "sing", "train")  # duran minutos u horas y se sigue trabajando mientras


def yield_cpu():
    """Prioridad baja: el sonido y la ventana de SURGE van antes que un entrenamiento."""
    # Los hilos de calculo que esperan duermen en vez de dar vueltas. Con el ordenador ocupado en otra cosa, separar la
    # voz de 4 s de musica tardo 31 s en vez de 40 (4 nucleos). Hay que decirlo antes de cargar torch.
    os.environ.setdefault("OMP_WAIT_POLICY", "PASSIVE")
    try:
        if os.name == "nt":
            import ctypes

            k = ctypes.windll.kernel32
            k.GetCurrentProcess.restype = ctypes.c_void_p
            k.SetPriorityClass.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
            k.SetPriorityClass(k.GetCurrentProcess(), 0x4000)  # BELOW_NORMAL_PRIORITY_CLASS
        else:
            os.nice(5)
    except Exception:  # noqa: BLE001  (sin permiso para cambiarla: se entrena igual)
        pass


def watch_app():
    """Si SURGE se cierra de golpe, esto no sigue trabajando solo por detras: lo que haya en disco vale para continuar."""
    pid = int(os.environ.get("SURGE_APP_PID") or 0)
    if pid <= 0:
        return
    if os.name == "nt":
        import ctypes

        k = ctypes.windll.kernel32
        k.OpenProcess.restype = ctypes.c_void_p
        k.OpenProcess.argtypes = [ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong]
        k.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        app = k.OpenProcess(0x00100000, 0, pid)  # SYNCHRONIZE
        if not app:
            return

        def closed():
            k.WaitForSingleObject(app, 0xFFFFFFFF)  # hasta que se cierre
    else:
        if os.getppid() != pid:
            return

        def closed():
            while os.getppid() == pid:
                time.sleep(1.0)

    import threading

    threading.Thread(target=lambda: (closed(), os._exit(3)), daemon=True).start()


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in COMMANDS:
        emit(event="error", message="Uso: voice_worker.py <%s> <peticion.json>" % "|".join(COMMANDS))
        return 2
    watch_app()
    if sys.argv[1] in LONG:
        yield_cpu()
    try:
        with open(sys.argv[2], "r", encoding="utf-8") as f:
            req = json.load(f)
        COMMANDS[sys.argv[1]](req)
        return 0
    except Exception as e:
        msg = str(e).strip() or e.__class__.__name__
        emit(event="error", message=msg[:500], detail=traceback.format_exc()[-1500:])
        return 1


if __name__ == "__main__":
    sys.exit(main())
