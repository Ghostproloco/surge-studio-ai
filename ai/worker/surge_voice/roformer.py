"""Sacar la voz de una cancion con Mel-Band RoFormer, en local (RICJURAM STUDIOS).

Dos redes con la misma forma, para usarlas una detras de otra:
  "voz"   la voz por un lado y la musica por otro. Deja mucha menos musica dentro que HTDemucs.
  "seca"  de esa voz, solo la principal: quita la reverb, los ecos y lo que esta abierto a los lados (dobles, coros).

Con lo que sale se entrena: una voz aprendida con reverb y dobles sale con ellos pegados.

La red es la de W.-T. Lu, J.-C. Wang y M. Won (2023), con la disposicion de capas de lucidrains/BS-RoFormer (MIT), escrita aqui
solo para usarla. Los pesos se bajan una vez de la pagina de sus autores, con huella fijada; se abren sin ejecutar nada del
archivo y se guardan a media precision en un formato que solo lleva numeros. El audio no sale del ordenador.
"""
import json
import os

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

from .autobase import replace
from .mel import mel_filterbank
from .resample import resample

SR, CHUNK = 44100, 8 * 44100  # se entreno con trozos de 8 s
SHAPE = {"dim": 384, "depth": 6, "heads": 8, "dim_head": 64, "mask_depth": 2, "bands": 60}
MODELS = {
    "voz": {
        "url": "https://huggingface.co/KimberleyJSN/melbandroformer/resolve/ac9b0614ab3cd7f77219e18ba494dfd93956c348/MelBandRoformer.ckpt",
        "size": 913106900, "sha256": "87201f4d31afb5bc79993230fc49446918425574db48c01c405e44f365c7559e",
        "file": "roformer_voz_87201f4d.safetensors", "label": "lo que separa la voz", "license": "MIT", "author": "Kimberley Jensen",
    },
    "seca": {
        "url": "https://huggingface.co/anvuew/dereverb_mel_band_roformer/resolve/cef05ad2b5b3145ea5c149d3ad5d1f8439b34d06/dereverb_mel_band_roformer_anvuew_sdr_19.1729.ckpt",
        "size": 913107578, "sha256": "9262877b87e9ebb0fb808a456b0a411fa677f5df31c8383c1254af531c078970",
        "file": "roformer_seca_9262877b.safetensors", "label": "lo que quita la reverb y los dobles", "license": "GPL-3.0", "author": "anvuew",
    },
}


# ------------------------------------------------------------------ la red
class RMSNorm(nn.Module):
    def __init__(self, dim):
        super().__init__()
        self.scale = dim ** 0.5
        self.gamma = nn.Parameter(torch.ones(dim))

    def forward(self, x):
        return F.normalize(x, dim=-1) * self.scale * self.gamma


def _turns(n, dim, device, dtype):
    """Posiciones rotatorias: (coseno, seno) de cada angulo, repetido para la pareja de valores que gira junta."""
    freqs = 1.0 / (10000 ** (torch.arange(0, dim, 2, device=device).float() / dim))
    a = (torch.arange(n, device=device).float()[:, None] * freqs[None]).repeat_interleave(2, dim=-1)
    return a.cos().to(dtype), a.sin().to(dtype)


def _turn(x, cs):
    swapped = torch.stack((-x[..., 1::2], x[..., 0::2]), dim=-1).flatten(-2)
    return x * cs[0] + swapped * cs[1]


class Attention(nn.Module):
    def __init__(self, dim, heads, dim_head):
        super().__init__()
        self.heads = heads
        self.norm = RMSNorm(dim)
        self.to_qkv = nn.Linear(dim, heads * dim_head * 3, bias=False)
        self.to_gates = nn.Linear(dim, heads)
        self.to_out = nn.Sequential(nn.Linear(heads * dim_head, dim, bias=False), nn.Dropout(0.0))

    def forward(self, x, cs):
        x = self.norm(x)
        b, n, _ = x.shape
        q, k, v = self.to_qkv(x).view(b, n, 3, self.heads, -1).permute(2, 0, 3, 1, 4)
        y = F.scaled_dot_product_attention(_turn(q, cs), _turn(k, cs), v)
        y = y * self.to_gates(x).permute(0, 2, 1)[..., None].sigmoid()
        return self.to_out(y.transpose(1, 2).reshape(b, n, -1))


class FeedForward(nn.Module):
    def __init__(self, dim):
        super().__init__()
        self.net = nn.Sequential(RMSNorm(dim), nn.Linear(dim, dim * 4), nn.GELU(), nn.Dropout(0.0), nn.Linear(dim * 4, dim), nn.Dropout(0.0))

    def forward(self, x):
        return self.net(x)


class Transformer(nn.Module):
    def __init__(self, dim, heads, dim_head):
        super().__init__()
        self.dim_head = dim_head
        self.layers = nn.ModuleList([nn.ModuleList([Attention(dim, heads, dim_head), FeedForward(dim)])])
        self.norm = RMSNorm(dim)

    def forward(self, x):
        cs = _turns(x.shape[1], self.dim_head, x.device, x.dtype)
        for attention, feed in self.layers:
            x = attention(x, cs) + x
            x = feed(x) + x
        return self.norm(x)


class BandSplit(nn.Module):
    def __init__(self, dim, sizes):
        super().__init__()
        self.sizes = sizes
        self.to_features = nn.ModuleList([nn.Sequential(RMSNorm(n), nn.Linear(n, dim)) for n in sizes])

    def forward(self, x):
        return torch.stack([f(p) for p, f in zip(x.split(self.sizes, dim=-1), self.to_features)], dim=-2)


class MaskEstimator(nn.Module):
    def __init__(self, dim, sizes, depth):
        super().__init__()
        self.to_freqs = nn.ModuleList()
        for n in sizes:
            dims, layers = (dim, *((dim * 4,) * depth), n * 2), []
            for i, (a, b) in enumerate(zip(dims[:-1], dims[1:])):
                layers += [nn.Linear(a, b)] + ([nn.Tanh()] if i < len(dims) - 2 else [])
            self.to_freqs.append(nn.Sequential(nn.Sequential(*layers), nn.GLU(dim=-1)))

    def forward(self, x):
        return torch.cat([f(p) for p, f in zip(x.unbind(dim=-2), self.to_freqs)], dim=-1)


class MelBandRoformer(nn.Module):
    """Estereo a 44,1 kHz. La cancion se mira por 60 bandas mel que se pisan; la red hace una mascara para cada una."""

    N, HOP = 2048, 441

    def __init__(self, dim, depth, heads, dim_head, mask_depth, bands):
        super().__init__()
        mel = torch.from_numpy(np.array(mel_filterbank(SR, self.N, bands)))
        mel[0][0] = mel[-1, -1] = 1.0  # la primera y la ultima frecuencia tambien entran
        on = mel > 0
        index = torch.arange(on.shape[1])[None].repeat(bands, 1)[on]
        sizes = tuple(int(4 * n) for n in on.sum(1))  # dos canales y parte real e imaginaria
        self.register_buffer("index", (index[:, None] * 2 + torch.arange(2)).flatten(), persistent=False)
        self.register_buffer("overlap", on.sum(0).float().repeat_interleave(2), persistent=False)
        self.register_buffer("window", torch.hann_window(self.N), persistent=False)
        self.layers = nn.ModuleList([nn.ModuleList([Transformer(dim, heads, dim_head), Transformer(dim, heads, dim_head)]) for _ in range(depth)])
        self.band_split = BandSplit(dim, sizes)
        self.mask_estimators = nn.ModuleList([MaskEstimator(dim, sizes, mask_depth)])

    def forward(self, x):
        """[lote, 2, T] -> [lote, 2, T] con lo que la red se queda."""
        b, c, size = x.shape
        X = torch.stft(x.reshape(b * c, size), self.N, self.HOP, self.N, self.window, return_complex=True)
        f, t = X.shape[1:]
        X = X.view(b, c, f, t).permute(0, 2, 1, 3).reshape(b, f * c, t)
        y = self.band_split(torch.view_as_real(X[:, self.index]).permute(0, 2, 1, 3).reshape(b, t, -1))
        n, d = y.shape[2:]
        for along_time, along_bands in self.layers:
            y = along_time(y.transpose(1, 2).reshape(b * n, t, d)).view(b, n, t, d).transpose(1, 2)
            y = along_bands(y.reshape(b * t, n, d)).view(b, t, n, d)
        m = torch.view_as_complex(self.mask_estimators[0](y).float().view(b, t, -1, 2).contiguous()).permute(0, 2, 1)
        mask = torch.zeros_like(X).index_add_(1, self.index, m) / self.overlap[None, :, None]
        Y = (X * mask).view(b, f, c, t).permute(0, 2, 1, 3).reshape(b * c, f, t)
        return torch.istft(Y, self.N, self.HOP, self.N, self.window, length=size).view(b, c, size)


# ----------------------------------------------------------------- archivos
def path_of(folder, name):
    return os.path.join(folder, MODELS[name]["file"])


def _mark(path):
    """El archivo que se preparo aqui: tamano y fecha. Comprobar su huella cada vez serian varios segundos."""
    return path + ".json"


def ready(folder, name):
    try:
        with open(_mark(path_of(folder, name)), encoding="utf-8") as f:
            told = json.load(f)
        return told["sha256"] == MODELS[name]["sha256"] and told["size"] == os.path.getsize(path_of(folder, name))
    except (OSError, ValueError, KeyError, TypeError):
        return False


def prepare(original, folder, name, shape=SHAPE):
    """Del archivo de sus autores, ya comprobado, al nuestro: solo tensores, a media precision (la mitad de sitio)."""
    from .surgevoice import safetensors_bytes

    d = torch.load(original, map_location="cpu", weights_only=True, mmap=True)
    d = d.get("state_dict", d)
    d = {k: v.half() for k, v in d.items() if "rotary_embed" not in k}  # esos angulos se calculan
    _check(build(shape), d)
    out = path_of(folder, name)
    data = safetensors_bytes(d)
    with open(out + ".tmp", "wb") as f:
        f.write(data)
    replace(out + ".tmp", out)
    with open(_mark(out) + ".tmp", "w", encoding="utf-8") as f:
        json.dump({"sha256": MODELS[name]["sha256"], "size": len(data)}, f)
    replace(_mark(out) + ".tmp", _mark(out))
    return out


def build(shape=SHAPE):
    with torch.device("cpu"):
        return MelBandRoformer(**shape).eval()


def _check(net, state):
    want = {k: tuple(v.shape) for k, v in net.state_dict().items()}
    have = {k: tuple(v.shape) for k, v in state.items()}
    if want != have:
        wrong = sorted(k for k in set(want) | set(have) if want.get(k) != have.get(k))
        raise ValueError("Los pesos no encajan con la red (%d no cuadran, por ejemplo %s)." % (len(wrong), wrong[0]))


def load(folder, name, shape=SHAPE):
    from .surgevoice import read_safetensors

    with open(path_of(folder, name), "rb") as f:
        state = read_safetensors(f.read())
    net = build(shape)
    _check(net, state)
    net.load_state_dict({k: v.float() for k, v in state.items()})
    return net


# ------------------------------------------------------------------- usarla
def chunks(size, step):
    """Donde empieza cada trozo. El ultimo se arrima al final: un trozo a medias, con silencio detras, sale peor."""
    if size <= CHUNK:
        return [0]
    out = list(range(0, size - CHUNK, step))
    return out + [size - CHUNK]


def _half(device):
    """La precision con la que mejor va cada tarjeta, la misma con la que entrena. None: precision completa."""
    if not str(device).startswith("cuda"):
        return None
    from .trainer import card_precision

    kind = card_precision(torch.cuda.get_device_name(), torch.cuda.get_device_capability()[0])
    return {"bf16": torch.bfloat16, "fp16": torch.float16}.get(kind)


def apply(net, x, device="cpu", overlap=0.25, progress=None):
    """x: [2, T] a 44,1 kHz. Por trozos de 8 s que se pisan, con fundido en lo que se pisan."""
    size, fade = x.shape[1], int(CHUNK * overlap)
    ramp = np.ones(CHUNK, np.float32)
    if fade:
        edge = (np.arange(fade, dtype=np.float32) + 1.0) / (fade + 1.0)
        ramp[:fade], ramp[-fade:] = edge, edge[::-1]
    out, weight = np.zeros_like(x), np.zeros(size, np.float32)
    starts = chunks(size, CHUNK - fade)
    half = _half(device)
    net.to(device)
    for i, a in enumerate(starts):
        part = x[:, a : a + CHUNK]
        n = part.shape[1]
        w = ramp[:n].copy()
        if a == 0:
            w[: fade or 1] = 1.0
        if a + n >= size:
            w[n - (fade or 1) :] = 1.0
        t = torch.from_numpy(np.ascontiguousarray(np.pad(part, ((0, 0), (0, CHUNK - n))))).to(device)
        with torch.inference_mode(), torch.autocast("cuda", half or torch.float16, enabled=half is not None):
            y = net(t[None])[0].float().cpu().numpy()[:, :n]
        out[:, a : a + n] += w * y
        weight[a : a + n] += w
        if progress:
            progress((i + 1) / len(starts))
    return out / np.maximum(weight, 1e-6)


def separate(net, wav, sr, device="cpu", progress=None):
    """wav: [canales, T] a 'sr'. Devuelve [2, T] a 'sr' con lo que la red se queda."""
    x = wav if wav.shape[0] == 2 else np.repeat(wav[:1], 2, axis=0)
    y = resample(apply(net, resample(x, sr, SR), device=device, progress=progress), SR, sr)
    size = wav.shape[1]
    return np.pad(y, ((0, 0), (0, max(0, size - y.shape[1]))))[:, :size]
