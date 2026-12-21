"""SURGE STUDIO AI - diagnostico del entorno de IA local.

Solo inspecciona el sistema: no descarga nada, no abre conexiones de red
y no carga modelos. Imprime un unico objeto JSON por la salida estandar.
"""
import json
import platform
import sys


def main():
    out = {
        "schema": 1,
        "python": platform.python_version(),
        "python_ok": sys.version_info >= (3, 10),
        "executable": "",  # no se informa la ruta (puede contener el nombre de usuario)
        "os": platform.system(),
        "machine": platform.machine(),
        "packages": {},
        "torch": {"installed": False},
    }
    for name in ("numpy", "scipy", "soundfile", "librosa", "onnxruntime", "torchaudio", "faiss", "praat-parselmouth"):
        mod = name.replace("-", "_")
        if name == "praat-parselmouth":
            mod = "parselmouth"
        try:
            m = __import__(mod)
            out["packages"][name] = getattr(m, "__version__", "instalado")
        except Exception:
            out["packages"][name] = None
    try:
        import torch  # noqa: WPS433

        t = {"installed": True, "version": torch.__version__, "cuda": False, "devices": []}
        try:
            t["cuda"] = bool(torch.cuda.is_available())
            if t["cuda"]:
                t["cuda_version"] = torch.version.cuda
                for i in range(torch.cuda.device_count()):
                    p = torch.cuda.get_device_properties(i)
                    t["devices"].append({"name": p.name, "vram_mb": int(p.total_memory // (1024 * 1024))})
        except Exception as e:  # pragma: no cover
            t["cuda_error"] = str(e)
        try:
            t["mps"] = bool(getattr(torch.backends, "mps", None) and torch.backends.mps.is_available())
        except Exception:
            t["mps"] = False
        out["torch"] = t
    except Exception:
        pass
    print(json.dumps(out))


if __name__ == "__main__":
    main()
