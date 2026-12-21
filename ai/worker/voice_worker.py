"""SURGE VOICE LAB - proceso trabajador (RICJURAM STUDIOS).

Uso: python -I voice_worker.py <orden> <peticion.json>
Ordenes: check, fetch-base, inspect, convert.
Escribe una linea JSON por evento en la salida estandar:
  {"event": "progress", "stage": "...", "value": 0..1}
  {"event": "result", ...}
  {"event": "error", "message": "..."}
La unica orden que usa la red es fetch-base (modelos base fijados por
huella SHA-256). Nunca se envia audio a ningun sitio.
"""
import json
import os
import sys
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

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


def emit(**kw):
    sys.stdout.write(json.dumps(kw) + "\n")
    sys.stdout.flush()


def progress(stage, value):
    emit(event="progress", stage=stage, value=round(float(value), 4))


def pick_device(pref):
    import torch

    if pref in ("auto", "cuda") and torch.cuda.is_available():
        return "cuda"
    if pref in ("auto", "mps") and getattr(torch.backends, "mps", None) and torch.backends.mps.is_available():
        return "mps"
    return "cpu"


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
    if out["cuda"]:
        p = torch.cuda.get_device_properties(0)
        out["gpu"] = {"name": p.name, "vram_mb": int(p.total_memory // (1024 * 1024))}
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
                progress("Descargando %s (%d de %d MB)" % (label, done >> 20, size >> 20), lo + (hi - lo) * min(1.0, done / size))
    if h.hexdigest() != sha:
        os.remove(part)
        raise ValueError("La huella SHA-256 de %s no coincide: descarga danada o archivo distinto del oficial." % label)
    os.replace(part, dest)


def cmd_fetch_base(req):
    import torch

    from surge_voice.safe_load import load_pinned_fairseq_state, sha256_file

    base = req["base_dir"]
    os.makedirs(base, exist_ok=True)
    spec_h, spec_r = BASE_FILES["hubert_base.pt"], BASE_FILES["rmvpe.pt"]
    rm = os.path.join(base, "rmvpe.pt")
    if not (os.path.isfile(rm) and sha256_file(rm) == spec_r["sha256"]):
        download(spec_r["url"], rm, spec_r["size"], spec_r["sha256"], "RMVPE (entonacion)", 0.0, 0.48)
    hub_t = os.path.join(base, HUBERT_TENSORS)
    if not os.path.isfile(hub_t):
        hub = os.path.join(base, "hubert_base.pt")
        if not (os.path.isfile(hub) and sha256_file(hub) == spec_h["sha256"]):
            download(spec_h["url"], hub, spec_h["size"], spec_h["sha256"], "HuBERT (contenido)", 0.48, 0.96)
        progress("Preparando HuBERT", 0.97)
        sd = load_pinned_fairseq_state(hub, spec_h["sha256"])
        torch.save(sd, hub_t + ".tmp")
        os.replace(hub_t + ".tmp", hub_t)
        os.remove(hub)
    # Comprobacion final: los dos se cargan sin codigo.
    torch.load(rm, map_location="cpu", weights_only=True)
    torch.load(hub_t, map_location="cpu", weights_only=True)
    progress("Listo", 1.0)
    emit(event="result", base=base_status(base))


def load_voice_model(path):
    from surge_voice.safe_load import load_weights_only
    from surge_voice.synth import load_rvc_model

    try:
        ckpt = load_weights_only(path)
    except Exception as e:
        raise ValueError("No se pudo leer el modelo de forma segura (puede contener codigo o estar danado): %s" % str(e).split("\n")[0][:200])
    return load_rvc_model(ckpt)


def cmd_inspect(req):
    model, info = load_voice_model(req["model"])
    params = sum(p.numel() for p in model.parameters())
    info["parameters"] = int(params)
    idx = req.get("index") or ""
    if idx:
        try:
            from surge_voice.pipeline import Index

            ix = Index(idx)
            want = 768 if info["version"] == "v2" else 256
            info["index"] = {"vectors": int(ix.index.ntotal), "dim": int(ix.dim), "compatible": ix.dim == want}
        except Exception as e:
            info["index"] = {"error": str(e)[:200]}
    emit(event="result", **info)


def cmd_convert(req):
    import numpy as np
    import torch

    from surge_voice.audio_io import read_wav, write_wav_float
    from surge_voice.hubert import HubertBase
    from surge_voice.pipeline import Converter, Index
    from surge_voice.rmvpe import RMVPE

    t0 = time.time()
    base = req["base_dir"]
    st = base_status(base)
    if not st["ready"]:
        raise ValueError("Faltan los modelos base. Instala el motor de Voice Lab.")
    threads = int(req.get("threads", 0))
    if threads > 0:
        torch.set_num_threads(threads)
    device = pick_device(req.get("device", "auto"))
    progress("Cargando el modelo de voz", 0.0)
    synth, info = load_voice_model(req["model"])
    synth.to(device)
    index = None
    if req.get("index") and float(req.get("index_rate", 0)) > 0:
        index = Index(req["index"])
        want = 768 if info["version"] == "v2" else 256
        if index.dim != want:
            raise ValueError("El indice es de %d dimensiones y el modelo necesita %d." % (index.dim, want))
    progress("Cargando HuBERT", 0.01)
    hub = HubertBase()
    hub.load_state_dict(HubertBase.remap(torch.load(os.path.join(base, HUBERT_TENSORS), map_location="cpu", weights_only=True)))
    hub.eval().to(device)
    rm = None
    if info["f0"]:
        rm = RMVPE(torch.load(os.path.join(base, "rmvpe.pt"), map_location="cpu", weights_only=True), device)
    audio, sr = read_wav(req["input"])
    conv = Converter(hub, rm, device)
    out = conv.convert(
        audio,
        sr,
        synth,
        info["version"],
        int(req.get("out_sr", 48000)),
        transpose=float(req.get("transpose", 0)),
        index=index,
        index_rate=float(req.get("index_rate", 0)),
        protect=float(req.get("protect", 0.33)),
        rms_mix=float(req.get("rms_mix", 0.25)),
        speaker=int(req.get("speaker", 0)),
        seed=int(req.get("seed", 0)),
        progress=progress,
    )
    peak = float(np.max(np.abs(out))) if len(out) else 0.0
    write_wav_float(req["output"], out, int(req.get("out_sr", 48000)))
    emit(event="result", output=req["output"], frames=int(len(out)), sample_rate=int(req.get("out_sr", 48000)),
         seconds=round(time.time() - t0, 2), input_seconds=round(len(audio) / sr, 3), device=device, peak=peak,
         model=info)


COMMANDS = {"check": cmd_check, "fetch-base": cmd_fetch_base, "inspect": cmd_inspect, "convert": cmd_convert}


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in COMMANDS:
        emit(event="error", message="Uso: voice_worker.py <%s> <peticion.json>" % "|".join(COMMANDS))
        return 2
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
