"""Sintetizador de los modelos de voz tipo RVC (v1/v2, con o sin F0).

Arquitectura VITS de RVC (proyecto Retrieval-based-Voice-Conversion-WebUI,
licencia MIT): codificador de texto con atencion relativa, flujo de
acoplamiento residual y vocoder HiFi-GAN con fuente armonica NSF.
Implementacion propia de SURGE (inferencia; train_model.py anade lo que
falta para entrenar); los nombres de los
pesos coinciden con los de los archivos .pth de RVC. La normalizacion de
pesos (weight_g/weight_v) se pliega al cargar.
"""
import math

import numpy as np
import torch
import torch.nn.functional as F
from torch import nn

LRELU = 0.1


def fold_all_weight_norms(sd):
    out = {}
    for k, v in sd.items():
        if k.endswith(".weight_v"):
            continue
        if k.endswith(".weight_g"):
            base = k[: -len("weight_g")]
            g = v.float()
            w = sd[base + "weight_v"].float()
            dims = tuple(range(1, w.dim()))
            out[base + "weight"] = w * (g / w.pow(2).sum(dim=dims, keepdim=True).sqrt())
        else:
            out[k] = v.float() if torch.is_floating_point(v) else v
    return out


def seq_mask(lengths, n):
    return (torch.arange(n, device=lengths.device)[None, :] < lengths[:, None]).float()


class LayerNorm(nn.Module):
    def __init__(self, c, eps=1e-5):
        super().__init__()
        self.c, self.eps = c, eps
        self.gamma = nn.Parameter(torch.ones(c))
        self.beta = nn.Parameter(torch.zeros(c))

    def forward(self, x):
        return F.layer_norm(x.transpose(1, -1), (self.c,), self.gamma, self.beta, self.eps).transpose(1, -1)


class RelAttention(nn.Module):
    def __init__(self, c, heads, window=10):
        super().__init__()
        self.h, self.k, self.window = heads, c // heads, window
        self.conv_q = nn.Conv1d(c, c, 1)
        self.conv_k = nn.Conv1d(c, c, 1)
        self.conv_v = nn.Conv1d(c, c, 1)
        self.conv_o = nn.Conv1d(c, c, 1)
        self.emb_rel_k = nn.Parameter(torch.zeros(1, 2 * window + 1, self.k))
        self.emb_rel_v = nn.Parameter(torch.zeros(1, 2 * window + 1, self.k))

    def _rel_emb(self, emb, length):
        pad = max(length - (self.window + 1), 0)
        start = max((self.window + 1) - length, 0)
        if pad > 0:
            emb = F.pad(emb, (0, 0, pad, pad))
        return emb[:, start : start + 2 * length - 1]

    @staticmethod
    def _rel_to_abs(x):
        b, h, l, _ = x.shape
        x = F.pad(x, (0, 1)).view(b, h, l * 2 * l)
        x = F.pad(x, (0, l - 1)).view(b, h, l + 1, 2 * l - 1)
        return x[:, :, :l, l - 1 :]

    @staticmethod
    def _abs_to_rel(x):
        b, h, l, _ = x.shape
        x = F.pad(x, (0, l - 1)).view(b, h, l * l + l * (l - 1))
        x = F.pad(x, (l, 0)).view(b, h, l, 2 * l)
        return x[:, :, :, 1:]

    def forward(self, x, mask):
        b, c, t = x.shape
        q = self.conv_q(x).view(b, self.h, self.k, t).transpose(2, 3) / math.sqrt(self.k)
        k = self.conv_k(x).view(b, self.h, self.k, t).transpose(2, 3)
        v = self.conv_v(x).view(b, self.h, self.k, t).transpose(2, 3)
        scores = torch.matmul(q, k.transpose(-2, -1))
        rel_k = self._rel_emb(self.emb_rel_k, t)
        scores = scores + self._rel_to_abs(torch.matmul(q, rel_k.unsqueeze(0).transpose(-2, -1)))
        scores = scores.masked_fill(mask == 0, -1e4)
        p = F.softmax(scores, dim=-1)
        out = torch.matmul(p, v)
        rel_v = self._rel_emb(self.emb_rel_v, t)
        out = out + torch.matmul(self._abs_to_rel(p), rel_v.unsqueeze(0))
        return self.conv_o(out.transpose(2, 3).contiguous().view(b, c, t))


class FFN(nn.Module):
    def __init__(self, c, fc, k):
        super().__init__()
        self.k = k
        self.conv_1 = nn.Conv1d(c, fc, k)
        self.conv_2 = nn.Conv1d(fc, c, k)

    def _pad(self, x):
        return x if self.k == 1 else F.pad(x, ((self.k - 1) // 2, self.k // 2))

    def forward(self, x, m):
        x = torch.relu(self.conv_1(self._pad(x * m)))
        return self.conv_2(self._pad(x * m)) * m


class AttnEncoder(nn.Module):
    def __init__(self, c, fc, heads, layers, k):
        super().__init__()
        self.attn_layers = nn.ModuleList([RelAttention(c, heads) for _ in range(layers)])
        self.norm_layers_1 = nn.ModuleList([LayerNorm(c) for _ in range(layers)])
        self.ffn_layers = nn.ModuleList([FFN(c, fc, k) for _ in range(layers)])
        self.norm_layers_2 = nn.ModuleList([LayerNorm(c) for _ in range(layers)])

    def forward(self, x, m):
        am = m.unsqueeze(2) * m.unsqueeze(-1)
        x = x * m
        for a, n1, f, n2 in zip(self.attn_layers, self.norm_layers_1, self.ffn_layers, self.norm_layers_2):
            x = n1(x + a(x, am))
            x = n2(x + f(x, m))
        return x * m


class TextEncoder(nn.Module):
    def __init__(self, in_dim, out_c, hid, fc, heads, layers, k, f0=True):
        super().__init__()
        self.out_c, self.hid = out_c, hid
        self.emb_phone = nn.Linear(in_dim, hid)
        if f0:
            self.emb_pitch = nn.Embedding(256, hid)
        self.encoder = AttnEncoder(hid, fc, heads, layers, k)
        self.proj = nn.Conv1d(hid, out_c * 2, 1)

    def forward(self, phone, pitch, lengths):
        x = self.emb_phone(phone)
        if pitch is not None:
            x = x + self.emb_pitch(pitch)
        x = F.leaky_relu(x * math.sqrt(self.hid), 0.1).transpose(1, -1)
        m = seq_mask(lengths, x.size(2)).unsqueeze(1).to(x.dtype)
        x = self.encoder(x * m, m)
        stats = self.proj(x) * m
        mu, logs = torch.split(stats, self.out_c, dim=1)
        return mu, logs, m


class WN(nn.Module):
    def __init__(self, hid, k, rate, layers, gin):
        super().__init__()
        self.hid, self.layers = hid, layers
        self.in_layers = nn.ModuleList()
        self.res_skip_layers = nn.ModuleList()
        if gin:
            self.cond_layer = nn.Conv1d(gin, 2 * hid * layers, 1)
        for i in range(layers):
            d = rate**i
            self.in_layers.append(nn.Conv1d(hid, 2 * hid, k, dilation=d, padding=(k * d - d) // 2))
            self.res_skip_layers.append(nn.Conv1d(hid, 2 * hid if i < layers - 1 else hid, 1))

    def forward(self, x, m, g):
        out = torch.zeros_like(x)
        g = self.cond_layer(g)
        for i in range(self.layers):
            a = self.in_layers[i](x) + g[:, i * 2 * self.hid : (i + 1) * 2 * self.hid]
            acts = torch.tanh(a[:, : self.hid]) * torch.sigmoid(a[:, self.hid :])
            rs = self.res_skip_layers[i](acts)
            if i < self.layers - 1:
                x = (x + rs[:, : self.hid]) * m
                out = out + rs[:, self.hid :]
            else:
                out = out + rs
        return out * m


class CouplingLayer(nn.Module):
    def __init__(self, c, hid, k, rate, layers, gin):
        super().__init__()
        self.half = c // 2
        self.pre = nn.Conv1d(self.half, hid, 1)
        self.enc = WN(hid, k, rate, layers, gin)
        self.post = nn.Conv1d(hid, self.half, 1)

    def reverse(self, x, m, g):
        x0, x1 = torch.split(x, [self.half] * 2, 1)
        h = self.enc(self.pre(x0) * m, m, g)
        mean = self.post(h) * m
        return torch.cat([x0, (x1 - mean) * m], 1)

    def forward_flow(self, x, m, g):
        x0, x1 = torch.split(x, [self.half] * 2, 1)
        h = self.enc(self.pre(x0) * m, m, g)
        mean = self.post(h) * m
        return torch.cat([x0, mean + x1 * m], 1)


class Flow(nn.Module):
    def __init__(self, c, hid, k, rate, layers, gin, n_flows=4):
        super().__init__()
        mods = []
        for _ in range(n_flows):
            mods += [CouplingLayer(c, hid, k, rate, layers, gin), nn.Identity()]
        self.flows = nn.ModuleList(mods)

    def forward_flow(self, x, m, g):
        for f in self.flows:
            x = torch.flip(x, [1]) if isinstance(f, nn.Identity) else f.forward_flow(x, m, g)
        return x

    def reverse(self, x, m, g):
        for f in reversed(self.flows):
            if isinstance(f, nn.Identity):
                x = torch.flip(x, [1])
            else:
                x = f.reverse(x, m, g)
        return x


def _pad(k, d=1):
    return (k * d - d) // 2


def _halfway(taps=12):
    """Filtro que da lo que vale una senal entre muestra y muestra."""
    h = torch.sinc(torch.arange(taps) - (taps - 1) / 2) * torch.kaiser_window(taps + 2, False, 6.0)[1:-1]
    return h / h.sum()


HALFWAY = _halfway()


class CleanAbs(torch.autograd.Function):
    """Valor absoluto calculado al doble de frecuencia: tambien entre muestra y muestra, y filtrado al volver. La derivada va escrita a mano para no
    guardar dos copias mas de cada capa mientras se entrena."""

    @staticmethod
    def forward(ctx, x, h):
        ctx.save_for_backward(x, h)
        between = F.conv1d(x, h, padding=6, groups=x.shape[1]).abs()
        return (x.abs() + F.conv1d(between, h, padding=5, groups=x.shape[1])) / 2

    @staticmethod
    def backward(ctx, g):
        x, h = ctx.saved_tensors
        c = x.shape[1]
        between = F.conv1d(g, h, padding=6, groups=c) * F.conv1d(x, h, padding=6, groups=c).sign()
        return (g * x.sign() + F.conv1d(between, h, padding=5, groups=c)) / 2, None


def clean_lrelu(x, slope):
    """leaky_relu sin «aliasing». Doblar la onda crea armonicos, y los que no caben vuelven como ruido mas grave que no sigue a la voz; calculandola al
    doble de frecuencia ya no vuelven. Es una recta, que no crea nada y pasa tal cual, mas el valor absoluto, que es lo unico que hay que filtrar.
    No lleva parametros: vale para los pesos de siempre."""
    return (1 + slope) / 2 * x + (1 - slope) / 2 * CleanAbs.apply(x, HALFWAY.to(x).expand(x.shape[1], 1, -1))


class ResBlock1(nn.Module):
    def __init__(self, c, k, ds):
        super().__init__()
        self.convs1 = nn.ModuleList([nn.Conv1d(c, c, k, 1, dilation=d, padding=_pad(k, d)) for d in ds])
        self.convs2 = nn.ModuleList([nn.Conv1d(c, c, k, 1, dilation=1, padding=_pad(k)) for _ in ds])

    def forward(self, x, act=F.leaky_relu):
        for c1, c2 in zip(self.convs1, self.convs2):
            x = c2(act(c1(act(x, LRELU)), LRELU)) + x
        return x


class ResBlock2(nn.Module):
    def __init__(self, c, k, ds):
        super().__init__()
        self.convs = nn.ModuleList([nn.Conv1d(c, c, k, 1, dilation=d, padding=_pad(k, d)) for d in ds])

    def forward(self, x, act=F.leaky_relu):
        for c in self.convs:
            x = c(act(x, LRELU)) + x
        return x


class SineSource(nn.Module):
    """Fuente armonica NSF: seno a la F0 en tramos sonoros, ruido en los
    sordos, mezclado por una capa lineal (m_source.l_linear)."""

    def __init__(self, sr):
        super().__init__()
        self.sr = sr
        self.l_linear = nn.Linear(1, 1)

    def forward(self, f0, upp):
        sine_amp, noise_std = 0.1, 0.003
        f0 = f0[:, None].transpose(1, 2)  # [B, T, 1]
        rad = (f0 / self.sr) % 1
        rand_ini = torch.rand(f0.shape[0], f0.shape[2], device=f0.device)
        rand_ini[:, 0] = 0
        rad[:, 0, :] = rad[:, 0, :] + rand_ini
        tmp = torch.cumsum(rad, 1) * upp
        tmp = F.interpolate(tmp.transpose(2, 1), scale_factor=float(upp), mode="linear", align_corners=True).transpose(2, 1)
        rad = F.interpolate(rad.transpose(2, 1), scale_factor=float(upp), mode="nearest").transpose(2, 1)
        tmp = tmp % 1
        wrap = (tmp[:, 1:, :] - tmp[:, :-1, :]) < 0
        shift = torch.zeros_like(rad)
        shift[:, 1:, :] = wrap * -1.0
        sine = torch.sin(torch.cumsum(rad + shift, dim=1) * 2 * np.pi) * sine_amp
        uv = (f0 > 0).float()
        uv = F.interpolate(uv.transpose(2, 1), scale_factor=float(upp), mode="nearest").transpose(2, 1)
        noise_amp = uv * noise_std + (1 - uv) * sine_amp / 3
        sine = sine * uv + noise_amp * torch.randn_like(sine)
        return torch.tanh(self.l_linear(sine))


MARGIN = 16  # fotogramas que ve la red a cada lado (unos 11 en todas las configuraciones), con holgura


class Generator(nn.Module):
    def __init__(self, cin, resblock, rks, rds, rates, up_c, uks, gin, sr=None, nsf=True):
        super().__init__()
        self.nk = len(rks)
        self.nsf = nsf
        self.clean = 0  # en cuantas de las ultimas capas se usa clean_lrelu: lo dice la voz (como se entreno)
        self.upp = int(np.prod(rates))
        self.conv_pre = nn.Conv1d(cin, up_c, 7, 1, padding=3)
        rb = ResBlock1 if str(resblock) == "1" else ResBlock2
        self.ups = nn.ModuleList()
        if nsf:
            self.m_source = SineSource(sr)
            self.noise_convs = nn.ModuleList()
        for i, (u, k) in enumerate(zip(rates, uks)):
            c = up_c // (2 ** (i + 1))
            self.ups.append(nn.ConvTranspose1d(up_c // (2**i), c, k, u, padding=(k - u) // 2))
            if nsf:
                if i + 1 < len(rates):
                    s = int(np.prod(rates[i + 1 :]))
                    self.noise_convs.append(nn.Conv1d(1, c, kernel_size=s * 2, stride=s, padding=s // 2))
                else:
                    self.noise_convs.append(nn.Conv1d(1, c, kernel_size=1))
        self.resblocks = nn.ModuleList()
        for i in range(len(self.ups)):
            c = up_c // (2 ** (i + 1))
            for k, d in zip(rks, rds):
                self.resblocks.append(rb(c, k, d))
        self.conv_post = nn.Conv1d(c, 1, 7, 1, padding=3, bias=False)
        if gin:
            self.cond = nn.Conv1d(gin, up_c, 1)

    def forward(self, x, f0=None, g=None):
        return self._net(x, self.m_source(f0, self.upp).transpose(1, 2) if self.nsf else None, g)

    def by_parts(self, x, f0=None, g=None, size=500, step=None, shifts=(0,)):
        """Lo mismo que forward, por tramos de `size` fotogramas (10 ms cada uno): gasta la memoria de un tramo y no la
        de toda la frase, y `step(0..1)` permite ensenar el avance o parar. Cada tramo se calcula con MARGIN fotogramas de
        mas por cada lado, que es mas de lo que alcanza a ver la red: el resultado es el mismo que de una vez.
        `shifts`: la voz se genera una vez por cada numero, con la fuente del tono retrasada esas muestras y el resultado
        vuelto a su sitio (natural.common dice para que). Sale una fila por cada uno."""
        har = self.m_source(f0, self.upp).transpose(1, 2) if self.nsf else None
        if har is not None and any(shifts):
            har = torch.cat([torch.roll(har, s, -1) for s in shifts])
        n, u, out = x.shape[-1], self.upp, []
        for a in range(0, n, size):
            b = min(n, a + size)
            lo, hi = max(0, a - MARGIN), min(n, b + MARGIN)
            y = self._net(x[..., lo:hi], har[..., lo * u : hi * u] if har is not None else None, g)
            out.append(y[..., (a - lo) * u : (b - lo) * u])
            if step:
                step(b / n)
        out = torch.cat(out, dim=-1)
        return torch.cat([torch.roll(y, -s, -1) for y, s in zip(out.split(1), shifts)]) if any(shifts) else out

    def _net(self, x, har, g):
        x = self.conv_pre(x) + self.cond(g)
        for i, up in enumerate(self.ups):
            x = up(F.leaky_relu(x, LRELU))
            if self.nsf:
                x = x + self.noise_convs[i](har)
            xs, act = None, clean_lrelu if i >= len(self.ups) - self.clean else F.leaky_relu
            for j in range(self.nk):
                y = self.resblocks[i * self.nk + j](x, act)
                xs = y if xs is None else xs + y
            x = xs / self.nk
        return torch.tanh(self.conv_post(F.leaky_relu(x)))


SR_NAMES = {"32k": 32000, "40k": 40000, "48k": 48000}


class Synthesizer(nn.Module):
    def __init__(self, cfg, version="v2", f0=True):
        super().__init__()
        (spec_c, seg, inter, hid, fc, heads, layers, k, p_drop, resblock, rks, rds, rates, up_c, uks, n_spk, gin, sr) = cfg[:18]
        sr = SR_NAMES.get(sr, sr) if isinstance(sr, str) else int(sr)
        self.sr, self.f0 = sr, f0
        self.line = False  # el tono va unido de vocal a vocal (natural.bridge): lo dice la voz (como se entreno)
        self.enc_p = TextEncoder(768 if version == "v2" else 256, inter, hid, fc, heads, layers, k, f0=f0)
        self.dec = Generator(inter, resblock, rks, rds, rates, up_c, uks, gin, sr=sr, nsf=f0)
        self.flow = Flow(inter, hid, 5, 1, 3, gin)
        self.emb_g = nn.Embedding(n_spk, gin)

    @torch.no_grad()
    def infer(self, phone, lengths, pitch, pitchf, sid, noise=0.66666, step=None, shifts=(0,)):
        g = self.emb_g(sid).unsqueeze(-1)
        mu, logs, m = self.enc_p(phone, pitch if self.f0 else None, lengths)
        z_p = (mu + torch.exp(logs) * torch.randn_like(mu) * noise) * m
        z = self.flow.reverse(z_p, m, g)
        size = 2000 // len(shifts) if z.device.type == "cuda" else 500
        return self.dec.by_parts(z * m, pitchf if self.f0 else None, g, size, step, shifts)


def load_rvc_model(ckpt):
    """ckpt: diccionario cargado con weights_only=True de un .pth de RVC.
    Devuelve (modelo, info) o lanza ValueError con un mensaje claro."""
    if not isinstance(ckpt, dict) or "weight" not in ckpt or "config" not in ckpt:
        raise ValueError("No es un modelo de voz RVC (faltan 'weight' o 'config'). Si es un punto de control de "
                         "entrenamiento (G_xxxx.pth), exporta primero el modelo pequeño.")
    w = ckpt["weight"]
    cfg = list(ckpt["config"])
    if len(cfg) < 18:
        raise ValueError("Configuración del modelo incompleta (%d valores)." % len(cfg))
    cfg[-3] = int(w["emb_g.weight"].shape[0])
    version = ckpt.get("version", "v1")
    if version not in ("v1", "v2"):
        raise ValueError("Versión de modelo no admitida: %s" % version)
    f0 = int(ckpt.get("f0", 1)) == 1
    phone_dim = w["enc_p.emb_phone.weight"].shape[1]
    if (version == "v2") != (phone_dim == 768):
        raise ValueError("El modelo dice ser %s pero sus pesos son de %d dimensiones." % (version, phone_dim))
    model = Synthesizer(cfg, version, f0)
    sd = fold_all_weight_norms({k: v for k, v in w.items() if not k.startswith("enc_q.")})
    missing, unexpected = model.load_state_dict(sd, strict=False)
    if missing or unexpected:
        raise ValueError("Los pesos no encajan con la arquitectura (faltan %d, sobran %d)." % (len(missing), len(unexpected)))
    # Como se entreno: si no lo dice (voces de antes de la 1.18 y .pth de otros programas), como siempre.
    model.line = ckpt.get("line") is True
    model.dec.clean = min(int(ckpt["clean"]), len(model.dec.ups)) if ckpt.get("clean") in (1, 2, 3, 4) else 0
    model.eval()
    info = {
        "version": version,
        "f0": f0,
        "sample_rate": model.sr,
        "speakers": cfg[-3],
        "info": str(ckpt.get("info", ""))[:200],
    }
    return model, info
