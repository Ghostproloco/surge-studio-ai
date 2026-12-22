"""Carga segura de pesos.

- Modelos de voz del usuario (.pth de RVC): torch.load(weights_only=True).
  PyTorch solo reconstruye tensores, listas, diccionarios y tipos basicos;
  un archivo con codigo incrustado se rechaza.
- Modelo HuBERT base (formato fairseq): su pickle incluye objetos de
  configuracion de fairseq. Solo se acepta el archivo con la huella SHA-256
  fijada y se lee con un deserializador restringido que nunca importa ni
  ejecuta nada fuera de la lista de reconstruccion de tensores: cualquier
  otra clase se sustituye por un objeto inerte. De ahi solo se toman los
  tensores del modelo.
"""
import hashlib
import io
import pickle

import torch


def sha256_file(path, chunk=1 << 20, progress=None):
    h = hashlib.sha256()
    done = 0
    with open(path, "rb") as f:
        while True:
            b = f.read(chunk)
            if not b:
                break
            h.update(b)
            done += len(b)
            if progress:
                progress(done)
    return h.hexdigest()


class _Inert:
    """Sustituto inerte de cualquier clase no permitida."""

    def __init__(self, *args, **kwargs):
        self._args = args

    def __setstate__(self, state):
        self._state = state

    def __call__(self, *args, **kwargs):
        return _Inert()


def _inert_factory(module, name):
    return type("Inert_%s_%s" % (module.replace(".", "_"), name), (_Inert,),
                {"_surge_module": module, "_surge_name": name})


_ALLOWED = {
    ("collections", "OrderedDict"),
    ("torch._utils", "_rebuild_tensor_v2"),
    ("torch._utils", "_rebuild_parameter"),
    ("torch._utils", "_rebuild_parameter_with_state"),
    ("torch", "Size"),
    ("builtins", "set"),
    ("builtins", "frozenset"),
    ("builtins", "slice"),
    ("fractions", "Fraction"),
}


class _RestrictedUnpickler(pickle.Unpickler):
    def find_class(self, module, name):
        if (module, name) in _ALLOWED:
            return super().find_class(module, name)
        if module == "torch" and name.endswith("Storage"):
            return super().find_class(module, name)
        if module == "torch" and name in ("float32", "float16", "bfloat16", "int64", "int32", "uint8", "bool"):
            return super().find_class(module, name)
        return _inert_factory(module, name)


class _RestrictedPickleModule:
    Unpickler = _RestrictedUnpickler
    __name__ = "surge_restricted_pickle"

    @staticmethod
    def load(f, **kw):
        return _RestrictedUnpickler(f, **kw).load()

    @staticmethod
    def loads(b, **kw):
        return _RestrictedUnpickler(io.BytesIO(b), **kw).load()


def load_pinned_fairseq_state(path, expected_sha256):
    """Devuelve el diccionario de tensores 'model' de un checkpoint fairseq
    cuya huella coincide exactamente con la esperada."""
    digest = sha256_file(path)
    if digest != expected_sha256:
        raise ValueError("La huella SHA-256 de %s no coincide (archivo dañado o distinto del oficial)." % path)
    ckpt = torch.load(path, map_location="cpu", weights_only=False, pickle_module=_RestrictedPickleModule)
    model = ckpt.get("model") if isinstance(ckpt, dict) else None
    if not isinstance(model, dict):
        raise ValueError("El archivo no contiene un modelo con el formato esperado.")
    out = {}
    for k, v in model.items():
        if isinstance(k, str) and torch.is_tensor(v):
            out[k] = v
    return out


def load_weights_only(path):
    """Carga un archivo de PyTorch sin permitir codigo (weights_only=True)."""
    return torch.load(path, map_location="cpu", weights_only=True)


def _plain(v):
    """True si 'v' solo tiene numeros, texto, listas, tuplas y diccionarios basicos."""
    from fractions import Fraction

    if v is None or isinstance(v, (bool, int, float, str, Fraction)):
        return True
    if isinstance(v, (list, tuple)):
        return all(_plain(x) for x in v)
    if isinstance(v, dict):
        return all(isinstance(k, str) and _plain(x) for k, x in v.items())
    return False


def load_pinned_demucs(path, expected_sha256, allowed_classes):
    """Lee un modelo de Demucs (formato 'paquete': klass, args, kwargs, state) con
    la huella fijada. Nada del archivo se ejecuta: la clase llega como un
    sustituto inerte y solo se acepta si su nombre esta en 'allowed_classes'
    ({(modulo, nombre)}); los argumentos deben ser datos basicos.
    Devuelve ((modulo, nombre), args, kwargs, state)."""
    digest = sha256_file(path)
    if digest != expected_sha256:
        raise ValueError("La huella SHA-256 de %s no coincide (archivo dañado o distinto del oficial)." % path)
    pkg = torch.load(path, map_location="cpu", weights_only=False, pickle_module=_RestrictedPickleModule)
    if not isinstance(pkg, dict) or "klass" not in pkg or "state" not in pkg:
        raise ValueError("El archivo no tiene el formato de un modelo de Demucs.")
    klass = pkg["klass"]
    key = (getattr(klass, "_surge_module", None), getattr(klass, "_surge_name", None))
    if key not in allowed_classes:
        raise ValueError("Tipo de modelo no admitido: %s.%s" % key)
    args, kwargs = pkg.get("args", ()), pkg.get("kwargs", {})
    if not _plain(list(args)) or not _plain(kwargs):
        raise ValueError("Los parámetros del modelo no son datos simples.")
    state = pkg["state"]
    if not isinstance(state, dict) or not all(isinstance(k, str) and torch.is_tensor(v) for k, v in state.items()):
        raise ValueError("Los pesos del modelo no tienen el formato esperado.")
    return key, list(args), dict(kwargs), state
