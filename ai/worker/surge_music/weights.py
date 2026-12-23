"""Los archivos de la IA de musica: cuales son, de donde vienen y si estan enteros.

ACE-Step 1.5, licencia MIT. Se bajan de la pagina oficial de sus autores, siempre de la misma revision y con su huella
SHA-256: si llega otra cosa, no se usa. Son safetensors (solo numeros); el unico .pt se abre sin ejecutar nada."""
import hashlib
import json
import os

LICENSE = "MIT"
SITE = "https://huggingface.co/ACE-Music/Ace-Step1.5"
_BASE = "https://huggingface.co/ACE-Music/Ace-Step1.5/resolve/19671f406d603126926c1b7e2adc169acbcade22/"
_XL = "https://huggingface.co/ACE-Music/acestep-v15-xl-turbo-diffusers/resolve/200ba991ae448051e14b0183157e35c2d27c9fb0/"
_SFT = "https://huggingface.co/ACE-Music/acestep-v15-xl-sft-diffusers/resolve/4bf7b60a63b27144f539f980927eeb89f5f912b0/"

# nombre en disco: (direccion, bytes, SHA-256)
COMMON = {
    "text/model.safetensors": (_BASE + "Qwen3-Embedding-0.6B/model.safetensors", 1191586416,
                               "0437e45c94563b09e13cb7a64478fc406947a93cb34a7e05870fc8dcd48e23fd"),
    "text/tokenizer.json": (_BASE + "Qwen3-Embedding-0.6B/tokenizer.json", 11423705,
                            "def76fb086971c7867b829c23a26261e38d9d74e02139253b38aeb9df8b4b50a"),
    "sound.safetensors": (_BASE + "vae/diffusion_pytorch_model.safetensors", 337431388,
                          "da17edb604c40deaf09e9b24974e590d1ca83a374070e5d0884cfa4bed9a99b0"),
    "silence.pt": (_BASE + "acestep-v15-turbo/silence_latent.pt", 3841215,
                   "a778e9dd942f5e8b2c09c55370782d318834432b03dabbcdf70e6ed49ad6358b"),
}
MODELS = {
    # La que cabe en casi cualquier tarjeta NVIDIA de los ultimos anos.
    "normal": {"normal.safetensors": (_BASE + "acestep-v15-turbo/model.safetensors", 4787825604,
                                      "3f6e0797fad420a39bd33979eb6e840e30989e34a3794e843d23b60ec6e422d7")},
    # Suena mejor y pide una tarjeta de 12 GB o mas.
    "large": {"large-1.safetensors": (_XL + "transformer/diffusion_pytorch_model-00001-of-00002.safetensors", 4986971904,
                                      "814723a63ba0b11dc4a7e8a5d43b8107c947fcdb5ab1e30c65469252272b35d7"),
              "large-2.safetensors": (_XL + "transformer/diffusion_pytorch_model-00002-of-00002.safetensors", 3350889672,
                                      "38ab6a8443be10b3c4bb0b784a5b78d471358d1b4982c139cb7893c455670b67"),
              "large-words.safetensors": (_XL + "condition_encoder/diffusion_pytorch_model.safetensors", 1218676312,
                                          "ca111ca95858c8d3c3678c986dda03df20778c0de009f57109c1052866d522b2"),
              "large-tokenizer.safetensors": (_SFT + "audio_tokenizer/diffusion_pytorch_model.safetensors", 210068124,
                                              "f8f46814109ba8bb451fef2122cb7ff58093856a9f2e5464e32f06b71404973b"),
              "large-detokenizer.safetensors": (_SFT + "audio_token_detokenizer/diffusion_pytorch_model.safetensors", 210026424,
                                                "744612a9406114fc5b3661e3682f9bd835dc737538b9777124c874303bbbb837")},
    # Escribe la melodia y la estructura antes de que nadie toque. Solo hace falta para crear desde cero.
    "planner": {"planner/model.safetensors": (_BASE + "acestep-5Hz-lm-1.7B/model.safetensors", 3708521528,
                                              "f161689da73e5ecefa28ff780d51c2d92a00f056d021d7933c779ed5c6cd7db8"),
                "planner/tokenizer.json": (_BASE + "acestep-5Hz-lm-1.7B/tokenizer.json", 24321939,
                                           "35af56c3f5cb3ea2cc578aa28a8937770981d504f183ac5c8c38baf4bbd4af4d")},
}


def files(name):
    """Todo lo que hace falta para ese modelo."""
    if name not in MODELS:
        raise ValueError("No conozco el modelo «%s»." % name)
    return dict(MODELS[name]) if name == "planner" else dict(COMMON, **MODELS[name])


def megabytes(name):
    return int(round(sum(size for _, size, _ in files(name).values()) / 1e6))


def _marks(folder):
    try:
        with open(os.path.join(folder, "comprobado.json"), encoding="utf-8") as f:
            j = json.load(f)
        return j if isinstance(j, dict) else {}
    except (OSError, ValueError):
        return {}


def _stamp(path):
    s = os.stat(path)
    return "%d:%d" % (s.st_size, s.st_mtime_ns)


def missing(folder, name):
    """Los que faltan o no tienen el tamano justo. No lee los archivos enteros: son gigas."""
    out = []
    for rel, (_, size, _) in files(name).items():
        p = os.path.join(folder, *rel.split("/"))
        if not (os.path.isfile(p) and os.path.getsize(p) == size):
            out.append(rel)
    return out


def sha256(path, told=None):
    h, done = hashlib.sha256(), 0
    with open(path, "rb") as f:
        while b := f.read(1 << 22):
            h.update(b)
            done += len(b)
            if told:
                told(done)
    return h.hexdigest()


def unverified(folder, name):
    """Los que hay que volver a comprobar: nunca se miro su huella, o han cambiado desde entonces."""
    marks = _marks(folder)
    return [r for r in files(name) if marks.get(r) != _stamp(os.path.join(folder, *r.split("/")))]


def mark(folder, rel):
    marks = _marks(folder)
    marks[rel] = _stamp(os.path.join(folder, *rel.split("/")))
    tmp = os.path.join(folder, "comprobado.json.tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(marks, f, indent=1)
    os.replace(tmp, os.path.join(folder, "comprobado.json"))
