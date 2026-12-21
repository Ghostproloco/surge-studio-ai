"""SURGE VOICE LAB - proceso trabajador (RICJURAM STUDIOS).

Uso: python -I voice_worker.py <orden> <peticion.json>
Ordenes: check, fetch-base, inspect, convert, dataset, train, export, separate.
Escribe una linea JSON por evento en la salida estandar:
  {"event": "progress", "stage": "...", "value": 0..1}
  {"event": "result", ...}
  {"event": "error", "message": "..."}
Solo usan la red fetch-base, train (la primera vez, para bajar los
modelos preentrenados de esa frecuencia) y separate (la primera vez, para
bajar el modelo de separacion oficial de Meta), siempre con archivos fijados
por huella SHA-256. Nunca se envia audio a ningun sitio.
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
            raise ValueError("Se pidio la GPU, pero el motor instalado es el de CPU. Instala el motor GPU (NVIDIA) "
                             "desde Voice Lab o elige CPU.")
        raise ValueError("Se pidio la GPU, pero PyTorch no encuentra una GPU NVIDIA utilizable (revisa el driver). "
                         "Elige CPU o Automatico.")
    if pref in ("auto", "mps") and getattr(torch.backends, "mps", None) and torch.backends.mps.is_available():
        return "mps"
    return "cpu"


def notice(message):
    emit(event="notice", message=message)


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
                vram_total_mb=int(p.total_memory // 2**20), bf16=bool(torch.cuda.is_bf16_supported()))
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
        raise ValueError("No se pudo leer el modelo de forma segura (puede contener codigo o estar danado): %s" % str(e).split("\n")[0][:200])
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
    if emb_index is not None:
        info["index"] = _index_info(emb_index, info["version"])
        info["index"]["embedded"] = True
    idx = req.get("index") or ""
    if idx and emb_index is None:
        try:
            import faiss

            info["index"] = _index_info(faiss.read_index(idx), info["version"])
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
    synth, info, emb_index, _man = load_voice_model(req["model"])
    synth.to(device)
    index = None
    if float(req.get("index_rate", 0)) > 0:
        if emb_index is not None:
            index = Index(index=emb_index)
        elif req.get("index"):
            index = Index(req["index"])
    if index is not None:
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
    apply_gpu_limits(req, device)

    def run_on(dev):
        conv = Converter(hub, rm, dev)
        return conv.convert(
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

    try:
        out = run_on(device)
    except Exception as e:  # noqa: BLE001
        # Sin memoria en la GPU: un unico reintento en la CPU, avisando (nunca en bucle).
        if device != "cuda" or not is_oom(e) or not req.get("cpu_fallback", True):
            raise
        import gc

        gc.collect()
        torch.cuda.empty_cache()
        notice("La GPU se quedo sin memoria; se repite la conversion en la CPU (mas lenta).")
        device = "cpu"
        synth.to(device)
        hub.to(device)
        if rm is not None:
            rm = RMVPE(torch.load(os.path.join(base, "rmvpe.pt"), map_location="cpu", weights_only=True), device)
        out = run_on(device)
    peak = float(np.max(np.abs(out))) if len(out) else 0.0
    write_wav_float(req["output"], out, int(req.get("out_sr", 48000)))
    emit(event="result", output=req["output"], frames=int(len(out)), sample_rate=int(req.get("out_sr", 48000)),
         seconds=round(time.time() - t0, 2), input_seconds=round(len(audio) / sr, 3), device=device, peak=peak,
         model=info)


def _load_base(base, device, need_rmvpe=True):
    import torch

    from surge_voice.hubert import HubertBase
    from surge_voice.rmvpe import RMVPE

    if not base_status(base)["ready"]:
        raise ValueError("Faltan los modelos base. Instala el motor de Voice Lab.")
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
        raise ValueError("Carpeta de entrenamiento no valida.")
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
        raise ValueError("No queda audio util: revisa que haya voz (no solo silencio) y que no este saturada.")
    progress("Cargando HuBERT y RMVPE", 0.25)
    hub, rm = _load_base(req["base_dir"], device)
    dsm.extract_features(ds_dir, ids, hub, rm, device, lambda st, v: progress(st, 0.25 + 0.75 * v))
    train, val = dsm.split_ids(ids)
    rep["train_pieces"], rep["val_pieces"] = len(train), len(val)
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
    req = dict(req, device=device, on_notice=notice)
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
        emit(event="epoch", **entry)

    status = trainer.run(req, on_step, on_epoch, pretrained=pre)
    emit(event="result", status=status, device=device)


def cmd_export(req):
    import datetime

    import numpy as np
    import torch

    from surge_voice import trainer
    from surge_voice.dataset import read_filelist
    from surge_voice.surgevoice import build_index, index_to_bytes, write_surgevoice
    from surge_voice.train_model import CONFIGS

    run_dir = req["run_dir"]
    ds_dir = _run_subdir(run_dir, "dataset")
    fl = read_filelist(ds_dir)
    sr_name = fl["sample_rate"]
    progress("Leyendo el punto de control", 0.05)
    ck = trainer.load_checkpoint_weights(run_dir)
    weights = {k: v.half() for k, v in ck["G"].items() if not k.startswith("enc_q.")}
    cfg = list(ck["config"])
    hist = ck["state"]["history"]
    epochs_done = ck["state"]["epoch"] - 1
    name = str(req["name"])[:80]
    progress("Creando el indice", 0.2)
    feats = [np.load(os.path.join(ds_dir, "3_feature768", pid + ".npy"), allow_pickle=False) for pid in fl["train"] + fl["val"]]
    index, n_ivf = build_index(np.concatenate(feats, 0))
    ib = index_to_bytes(index)
    progress("Guardando el modelo", 0.7)
    info = "%s - %d epocas - SURGE STUDIO AI" % (name, epochs_done)
    sr_int = CONFIGS[sr_name]["sr"] if sr_name in CONFIGS else int(cfg[-1])
    exp = req.get("export_dir") or ""
    pth = idx_path = ""
    if exp:
        os.makedirs(exp, exist_ok=True)
        safe = "".join(c for c in name if c.isalnum() or c in " -_") or "modelo"
        pth = os.path.join(exp, safe + ".pth")
        torch.save({"weight": weights, "config": cfg, "info": info, "sr": sr_name, "f0": 1, "version": "v2"}, pth + ".tmp")
        os.replace(pth + ".tmp", pth)
        import faiss

        idx_path = os.path.join(exp, "added_IVF%d_Flat_nprobe_1_%s_v2.index" % (n_ivf, safe))
        faiss.write_index(index, idx_path)
    last = hist[-1] if hist else {}
    rep = fl.get("report", {})
    manifest = {
        "name": name,
        "creator": str(req.get("creator", ""))[:120],
        "created_at": datetime.datetime.now(datetime.timezone.utc).replace(microsecond=0).isoformat(),
        "app": "%s %s" % (APP, req.get("app_version", "")),
        "consent": req.get("consent") or {},
        "rvc": {"version": "v2", "f0": True, "sample_rate": sr_int, "sr": sr_name, "config": cfg},
        "training": {
            "epochs": epochs_done,
            "steps": ck["state"]["global_step"],
            "batch_size": ck.get("batch_size"),
            "dataset_seconds": rep.get("kept_seconds"),
            "train_pieces": len(fl["train"]),
            "val_pieces": len(fl["val"]),
            "last_epoch": last,
        },
    }
    write_surgevoice(req["output"], weights, manifest, ib)
    progress("Listo", 1.0)
    emit(event="result", output=req["output"], pth=pth, index=idx_path, vectors=int(index.ntotal), n_ivf=int(n_ivf),
         epochs=epochs_done, bytes=os.path.getsize(req["output"]))


def cmd_separate(req):
    """Separa un WAV en pistas: {"input", "out_dir", "base_name", "mode": "4"|"2",
    "model_dir", "device"}. El modelo se baja la primera vez (huella fijada)."""
    import numpy as np
    import torch

    from surge_voice.audio_io import read_wav, write_wav_float
    from surge_voice.safe_load import sha256_file
    from surge_voice.stems import MODELS, STEM_NAMES, load_model, separate

    spec = MODELS["htdemucs"]
    if len(str(spec.get("sha256", ""))) != 64 or int(spec.get("size", 0)) <= 0:
        raise RuntimeError("El modelo de separacion no tiene huella fijada en esta version")
    os.makedirs(req["model_dir"], exist_ok=True)
    path = os.path.join(req["model_dir"], spec["file"])
    if not (os.path.isfile(path) and os.path.getsize(path) == spec["size"] and sha256_file(path) == spec["sha256"]):
        download(spec["url"], path, spec["size"], spec["sha256"], "modelo de separacion (HTDemucs)", 0.0, 0.25)
    progress("Cargando el modelo", 0.26)
    device = pick_device(req.get("device", "auto"))
    torch.set_num_threads(max(1, min(8, os.cpu_count() or 1)))
    model = load_model(path, spec["sha256"])
    x, sr = read_wav(req["input"])
    wav = np.ascontiguousarray(x.T)
    progress("Separando", 0.3)
    apply_gpu_limits(req, device)

    def run_on(dev):
        return separate(model, wav, sr, device=dev,
                        progress=lambda f: progress("Separando (%d %%)" % int(f * 100), 0.3 + 0.65 * f))

    try:
        stems = run_on(device)
    except Exception as e:  # noqa: BLE001
        if device != "cuda" or not is_oom(e) or not req.get("cpu_fallback", True):
            raise
        import gc

        gc.collect()
        torch.cuda.empty_cache()
        notice("La GPU se quedo sin memoria; se repite la separacion en la CPU (mas lenta).")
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
    emit(event="result", stems=out, device=device, model="htdemucs", samplerate=sr)


COMMANDS = {"hw": cmd_hw, "check": cmd_check, "fetch-base": cmd_fetch_base, "inspect": cmd_inspect, "convert": cmd_convert,
            "dataset": cmd_dataset, "train": cmd_train, "export": cmd_export, "separate": cmd_separate}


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
