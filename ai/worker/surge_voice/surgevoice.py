"""Formato .surgevoice y exportacion de modelos entrenados.

Un .surgevoice es un ZIP con exactamente estos archivos:
  manifest.json      quien lo creo, declaracion de permiso, configuracion,
                     datos del entrenamiento y huella SHA-256 de los demas
  model.safetensors  pesos (formato safetensors: cabecera JSON + datos)
  model.index        (opcional) indice faiss de las caracteristicas
Al abrirlo se rechaza cualquier otro nombre, carpeta, ruta con "..",
tamano excesivo o huella que no coincida. Los pesos se leen sin pickle.

Tambien se exporta el par .pth + .index de RVC para usarlo en otros
programas compatibles.
"""
import hashlib
import io
import json
import math
import os
import struct
import zipfile

import numpy as np
import torch

from .autobase import replace

FORMAT = "surgevoice"
FORMAT_VERSION = 1
NAMES = {"manifest.json": 1 << 20, "model.safetensors": 1 << 30, "model.index": 2 << 30}
_DT = {torch.float16: "F16", torch.float32: "F32", torch.bfloat16: "BF16", torch.int64: "I64"}
_DT_INV = {v: k for k, v in _DT.items()}
_SIZE = {"F16": 2, "F32": 4, "BF16": 2, "I64": 8}


# ---------------------------------------------------------------- safetensors
def safetensors_bytes(tensors, metadata=None):
    header, chunks, off = {}, [], 0
    for name in sorted(tensors):
        t = tensors[name].detach().cpu().contiguous()
        if t.dtype not in _DT:
            raise ValueError("Tipo no admitido en %s: %s" % (name, t.dtype))
        b = t.view(torch.uint8).numpy().tobytes() if t.numel() else b""
        header[name] = {"dtype": _DT[t.dtype], "shape": list(t.shape), "data_offsets": [off, off + len(b)]}
        chunks.append(b)
        off += len(b)
    if metadata:
        header["__metadata__"] = {str(k): str(v) for k, v in metadata.items()}
    h = json.dumps(header, separators=(",", ":")).encode("utf-8")
    h += b" " * ((8 - len(h) % 8) % 8)
    return struct.pack("<Q", len(h)) + h + b"".join(chunks)


def read_safetensors(data):
    if len(data) < 8:
        raise ValueError("Pesos dañados (archivo demasiado corto).")
    n = struct.unpack("<Q", data[:8])[0]
    if n > min(100 << 20, len(data) - 8):
        raise ValueError("Pesos dañados (cabecera de tamaño no válido).")
    try:
        header = json.loads(data[8 : 8 + n].decode("utf-8"))
    except Exception:
        raise ValueError("Pesos dañados (cabecera ilegible).")
    if not isinstance(header, dict):
        raise ValueError("Pesos dañados (cabecera no válida).")
    buf = data[8 + n :]
    out, spans = {}, []
    for name, info in header.items():
        if name == "__metadata__":
            continue
        dt = info.get("dtype") if isinstance(info, dict) else None
        if dt not in _DT_INV:
            raise ValueError("Tipo de dato no admitido en %s." % name)
        shape = info.get("shape")
        offs = info.get("data_offsets")
        if not (isinstance(shape, list) and all(isinstance(s, int) and s >= 0 for s in shape)):
            raise ValueError("Forma no válida en %s." % name)
        if not (isinstance(offs, list) and len(offs) == 2 and all(isinstance(o, int) for o in offs)):
            raise ValueError("Desplazamientos no válidos en %s." % name)
        a, b = offs
        if not (0 <= a <= b <= len(buf)) or b - a != math.prod(shape) * _SIZE[dt]:
            raise ValueError("Datos fuera de rango en %s." % name)
        spans.append((a, b))
        if b == a:
            out[name] = torch.empty(shape, dtype=_DT_INV[dt])
            continue
        arr = np.frombuffer(buf, dtype=np.uint8, count=b - a, offset=a).copy()
        out[name] = torch.from_numpy(arr).view(_DT_INV[dt]).reshape(shape)
    spans.sort()
    pos = 0
    for a, b in spans:
        if a != pos:
            raise ValueError("Pesos dañados (datos solapados o con huecos).")
        pos = b
    if pos != len(buf):
        raise ValueError("Pesos dañados (datos sobrantes).")
    return out


# ---------------------------------------------------------------- contenedor
def _sha(b):
    return hashlib.sha256(b).hexdigest()


def write_surgevoice(path, weights, manifest, index_bytes=None):
    model = safetensors_bytes(weights)
    files = {"model.safetensors": model}
    if index_bytes is not None:
        files["model.index"] = bytes(index_bytes)
    man = dict(manifest)
    man["format"], man["format_version"] = FORMAT, FORMAT_VERSION
    man["files"] = {k: {"sha256": _sha(v), "bytes": len(v)} for k, v in files.items()}
    files["manifest.json"] = json.dumps(man, ensure_ascii=False, indent=1).encode("utf-8")
    tmp = path + ".tmp"
    with zipfile.ZipFile(tmp, "w", compression=zipfile.ZIP_STORED) as z:
        for name in ("manifest.json", "model.safetensors", "model.index"):
            if name in files:
                z.writestr(name, files[name])
    replace(tmp, path)
    return man


def read_manifest(path):
    """Solo el manifiesto, sin leer los pesos (para mostrar datos; al cargar la voz se comprueba todo)."""
    try:
        with zipfile.ZipFile(path, "r") as z:
            info = z.getinfo("manifest.json")
            if info.file_size > NAMES["manifest.json"]:
                raise ValueError("El manifiesto del .surgevoice es demasiado grande.")
            man = json.loads(z.read("manifest.json").decode("utf-8"))
    except (zipfile.BadZipFile, KeyError, UnicodeDecodeError, json.JSONDecodeError):
        raise ValueError("El archivo .surgevoice está dañado.")
    if not isinstance(man, dict) or man.get("format") != FORMAT:
        raise ValueError("El archivo .surgevoice está dañado.")
    return man


def read_surgevoice(path):
    """Devuelve (ckpt_rvc, manifest, index_bytes|None) tras validarlo todo."""
    try:
        z = zipfile.ZipFile(path, "r")
    except zipfile.BadZipFile:
        raise ValueError("El archivo .surgevoice está dañado (no es un ZIP válido).")
    with z:
        infos = z.infolist()
        seen = set()
        for info in infos:
            name = info.filename
            if name not in NAMES or name in seen:
                raise ValueError("El .surgevoice contiene un archivo no permitido: %s" % name[:80])
            if info.flag_bits & 0x1:
                raise ValueError("El .surgevoice esta cifrado.")
            if info.file_size > NAMES[name]:
                raise ValueError("El archivo %s del .surgevoice es demasiado grande." % name)
            seen.add(name)
        if "manifest.json" not in seen or "model.safetensors" not in seen:
            raise ValueError("Al .surgevoice le falta manifest.json o model.safetensors.")
        data = {n: z.read(n) for n in seen}
    try:
        man = json.loads(data["manifest.json"].decode("utf-8"))
    except Exception:
        raise ValueError("El manifiesto del .surgevoice no se puede leer.")
    if man.get("format") != FORMAT or not isinstance(man.get("files"), dict):
        raise ValueError("No es un modelo .surgevoice.")
    if int(man.get("format_version", 0)) > FORMAT_VERSION:
        raise ValueError("Este .surgevoice es de una versión más nueva de SURGE STUDIO AI.")
    for name in seen - {"manifest.json"}:
        want = man["files"].get(name, {}).get("sha256")
        if want != _sha(data[name]):
            raise ValueError("La huella de %s no coincide: el modelo está dañado o modificado." % name)
    for name in man["files"]:
        if name not in seen:
            raise ValueError("Falta %s en el .surgevoice." % name)
    rvc = man.get("rvc") or {}
    ckpt = {
        "weight": read_safetensors(data["model.safetensors"]),
        "config": rvc.get("config"),
        "version": rvc.get("version", "v2"),
        "f0": 1 if rvc.get("f0", True) else 0,
        "line": rvc.get("line"),
        "clean": rvc.get("clean"),
        "info": man.get("name", ""),
    }
    if not isinstance(ckpt["config"], list):
        raise ValueError("El manifiesto no trae la configuración del modelo.")
    return ckpt, man, data.get("model.index")


# ---------------------------------------------------------------- indice
def build_index(feats, seed=0):
    """Indice faiss de RVC: IVF con n = min(16*sqrt(N), N/39) listas (plano
    si hay muy pocos vectores); con mas de 200 000 vectores se resumen antes
    en 10 000 centros."""
    import faiss

    x = np.ascontiguousarray(feats, dtype=np.float32)
    if x.shape[0] > 200000:
        km = faiss.Kmeans(x.shape[1], 10000, niter=20, seed=seed)
        km.train(x)
        x = np.ascontiguousarray(km.centroids, dtype=np.float32)
    n = x.shape[0]
    n_ivf = min(int(16 * math.sqrt(n)), n // 39)
    if n_ivf >= 1:
        index = faiss.index_factory(x.shape[1], "IVF%d,Flat" % n_ivf)
        faiss.extract_index_ivf(index).nprobe = 1
        index.train(x)
        for i in range(0, n, 8192):
            index.add(x[i : i + 8192])
    else:
        index = faiss.IndexFlatL2(x.shape[1])
        index.add(x)
    return index, n_ivf


def read_index_file(path):
    """El indice de un archivo. Lo abre Python y no faiss: en Windows, faiss no encuentra las rutas con tildes o enes."""
    import faiss

    with open(path, "rb") as f:
        return faiss.read_index(faiss.PyCallbackIOReader(f.read))


def write_index_file(path, index):
    """Lo mismo al guardar: si no, el entrenamiento entero acababa en un error por llamarse la voz «Begoña»."""
    import faiss

    with open(path + ".tmp", "wb") as f:
        faiss.write_index(index, faiss.PyCallbackIOWriter(f.write))
    replace(path + ".tmp", path)


def index_to_bytes(index):
    import faiss

    return faiss.serialize_index(index).tobytes()


def index_from_bytes(b):
    import faiss

    return faiss.deserialize_index(np.frombuffer(b, dtype=np.uint8).copy())
