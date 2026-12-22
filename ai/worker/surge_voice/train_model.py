"""Modelos para entrenar voces tipo RVC v2 (implementacion propia).

- weight_norm(): normalizacion de pesos con parametros weight_g/weight_v
  (los mismos nombres que los .pth de RVC), sin depender de la API antigua
  de PyTorch.
- TrainSynth: el sintetizador de inferencia (synth.Synthesizer) mas el
  codificador posterior (enc_q) y el paso de entrenamiento.
- MultiPeriodDiscriminator: discriminador de escala y de periodos
  2, 3, 5, 7, 11, 17, 23 y 37.
- Perdidas de VITS/HiFi-GAN: discriminador y generador por minimos
  cuadrados, coincidencia de rasgos y divergencia KL.

Configuraciones v2 con entonacion a 32, 40 y 48 kHz (las de RVC).
"""
import torch
import torch.nn.functional as F
from torch import nn

from .synth import WN, Synthesizer, seq_mask

LRELU = 0.1

# [spec_channels, segment_size, inter, hidden, filter, heads, layers, kernel, p_dropout, resblock,
#  resblock_kernels, resblock_dilations, upsample_rates, upsample_initial, upsample_kernels, n_spk, gin, sr]
_COMMON = [192, 192, 768, 2, 6, 3, 0, "1", [3, 7, 11], [[1, 3, 5], [1, 3, 5], [1, 3, 5]]]
CONFIGS = {
    "40k": {
        "sr": 40000, "n_fft": 2048, "hop": 400, "win": 2048, "n_mels": 125, "segment": 12800,
        "model": [1025, 32] + _COMMON + [[10, 10, 2, 2], 512, [16, 16, 4, 4], 109, 256, 40000],
    },
    "48k": {
        "sr": 48000, "n_fft": 2048, "hop": 480, "win": 2048, "n_mels": 128, "segment": 17280,
        "model": [1025, 32] + _COMMON + [[12, 10, 2, 2], 512, [24, 20, 4, 4], 109, 256, 48000],
    },
    "32k": {
        "sr": 32000, "n_fft": 1024, "hop": 320, "win": 1024, "n_mels": 80, "segment": 12800,
        "model": [513, 32] + _COMMON + [[10, 8, 2, 2], 512, [20, 16, 4, 4], 109, 256, 32000],
    },
}


def _wn_weight(m):
    v = m.weight_v
    dims = tuple(range(1, v.dim()))
    return v * (m.weight_g / v.pow(2).sum(dim=dims, keepdim=True).sqrt())


def _wn_hook(m, _inp):
    m.weight = _wn_weight(m)


def weight_norm(m):
    w = m.weight.detach()
    del m._parameters["weight"]
    dims = tuple(range(1, w.dim()))
    m.weight_g = nn.Parameter(w.pow(2).sum(dim=dims, keepdim=True).sqrt().clone())
    m.weight_v = nn.Parameter(w.clone())
    m.weight = _wn_weight(m)
    m.register_forward_pre_hook(_wn_hook)
    return m


def _wn_wavenet(wn):
    for layer in list(wn.in_layers) + list(wn.res_skip_layers):
        weight_norm(layer)
    if hasattr(wn, "cond_layer"):
        weight_norm(wn.cond_layer)


class PosteriorEncoder(nn.Module):
    def __init__(self, cin, cout, hid, k, rate, layers, gin):
        super().__init__()
        self.out_c = cout
        self.pre = nn.Conv1d(cin, hid, 1)
        self.enc = WN(hid, k, rate, layers, gin)
        self.proj = nn.Conv1d(hid, cout * 2, 1)

    def forward(self, x, lengths, g):
        m = seq_mask(lengths, x.size(2)).unsqueeze(1).to(x.dtype)
        x = self.enc(self.pre(x) * m, m, g)
        stats = self.proj(x) * m
        mu, logs = torch.split(stats, self.out_c, dim=1)
        z = (mu + torch.randn_like(mu) * torch.exp(logs)) * m
        return z, mu, logs, m


def rand_slice(x, lengths, size):
    """Trozo aleatorio de `size` tramas de cada elemento del lote."""
    b = x.size(0)
    hi = (lengths - size + 1).clamp_min(1)
    ids = (torch.rand([b], device=x.device) * hi).long()
    return slice_frames(x, ids, size), ids


def slice_frames(x, ids, size):
    out = x.new_zeros(x.shape[:-1] + (size,))
    for i in range(x.size(0)):
        s = int(ids[i])
        piece = x[i, ..., s : s + size]
        out[i, ..., : piece.shape[-1]] = piece
    return out


class TrainSynth(Synthesizer):
    def __init__(self, cfg, segment_frames):
        super().__init__(cfg, "v2", True)
        spec_c, inter, hid, gin = cfg[0], cfg[2], cfg[3], cfg[16]
        self.segment_frames = segment_frames
        self.enc_q = PosteriorEncoder(spec_c, inter, hid, 5, 1, 16, gin)
        for up in self.dec.ups:
            weight_norm(up)
        for rb in self.dec.resblocks:
            for c in list(rb.convs1) + list(rb.convs2):
                weight_norm(c)
        for f in self.flow.flows:
            if not isinstance(f, nn.Identity):
                _wn_wavenet(f.enc)
        _wn_wavenet(self.enc_q.enc)

    def forward(self, phone, phone_lengths, pitch, pitchf, spec, spec_lengths, sid):
        g = self.emb_g(sid).unsqueeze(-1)
        m_p, logs_p, _ = self.enc_p(phone, pitch, phone_lengths)
        z, m_q, logs_q, y_mask = self.enc_q(spec, spec_lengths, g)
        z_p = self.flow.forward_flow(z, y_mask, g)
        z_slice, ids = rand_slice(z, spec_lengths, self.segment_frames)
        pf = slice_frames(pitchf, ids, self.segment_frames)
        o = self.dec(z_slice, pf, g=g)
        return o, ids, y_mask, (z, z_p, m_p, logs_p, m_q, logs_q)

    @torch.no_grad()
    def reconstruct(self, spec, spec_lengths, pitchf, sid):
        """Voz reconstruida desde el espectrograma real (media del posterior):
        mide lo bien que el vocoder reproduce la voz de validacion."""
        g = self.emb_g(sid).unsqueeze(-1)
        _, m_q, _, y_mask = self.enc_q(spec, spec_lengths, g)
        return self.dec(m_q * y_mask, pitchf, g=g)

    @torch.no_grad()
    def convert(self, phone, lengths, pitch, pitchf, sid, noise=0.66666):
        """El camino real de una conversion (sin mirar el audio): contenido + tono -> voz."""
        g = self.emb_g(sid).unsqueeze(-1)
        mu, logs, m = self.enc_p(phone, pitch, lengths)
        z = self.flow.reverse((mu + torch.exp(logs) * torch.randn_like(mu) * noise) * m, m, g)
        return self.dec(z * m, pitchf, g=g)

    def export_weights(self):
        """Pesos del modelo pequeno de RVC: sin enc_q, en media precision."""
        return {k: v.detach().half().cpu().clone() for k, v in self.state_dict().items() if not k.startswith("enc_q.")}


def _pad(k, d=1):
    return (k * d - d) // 2


class DiscriminatorS(nn.Module):
    def __init__(self):
        super().__init__()
        self.convs = nn.ModuleList([
            weight_norm(nn.Conv1d(1, 16, 15, 1, padding=7)),
            weight_norm(nn.Conv1d(16, 64, 41, 4, groups=4, padding=20)),
            weight_norm(nn.Conv1d(64, 256, 41, 4, groups=16, padding=20)),
            weight_norm(nn.Conv1d(256, 1024, 41, 4, groups=64, padding=20)),
            weight_norm(nn.Conv1d(1024, 1024, 41, 4, groups=256, padding=20)),
            weight_norm(nn.Conv1d(1024, 1024, 5, 1, padding=2)),
        ])
        self.conv_post = weight_norm(nn.Conv1d(1024, 1, 3, 1, padding=1))

    def forward(self, x):
        fmap = []
        for c in self.convs:
            x = F.leaky_relu(c(x), LRELU)
            fmap.append(x)
        x = self.conv_post(x)
        fmap.append(x)
        return torch.flatten(x, 1, -1), fmap


class DiscriminatorP(nn.Module):
    def __init__(self, period, k=5, s=3):
        super().__init__()
        self.period = period
        chans = [1, 32, 128, 512, 1024]
        convs = [weight_norm(nn.Conv2d(a, b, (k, 1), (s, 1), padding=(_pad(k), 0))) for a, b in zip(chans[:-1], chans[1:])]
        convs.append(weight_norm(nn.Conv2d(1024, 1024, (k, 1), 1, padding=(_pad(k), 0))))
        self.convs = nn.ModuleList(convs)
        self.conv_post = weight_norm(nn.Conv2d(1024, 1, (3, 1), 1, padding=(1, 0)))

    def forward(self, x):
        b, c, t = x.shape
        if t % self.period:
            x = F.pad(x, (0, self.period - t % self.period), "reflect")
            t = x.shape[-1]
        x = x.view(b, c, t // self.period, self.period)
        fmap = []
        for cv in self.convs:
            x = F.leaky_relu(cv(x), LRELU)
            fmap.append(x)
        x = self.conv_post(x)
        fmap.append(x)
        return torch.flatten(x, 1, -1), fmap


class MultiPeriodDiscriminator(nn.Module):
    PERIODS = (2, 3, 5, 7, 11, 17, 23, 37)

    def __init__(self):
        super().__init__()
        self.discriminators = nn.ModuleList([DiscriminatorS()] + [DiscriminatorP(p) for p in self.PERIODS])

    def forward(self, y, y_hat):
        rs, gs, frs, fgs = [], [], [], []
        for d in self.discriminators:
            r, fr = d(y)
            g, fg = d(y_hat)
            rs.append(r)
            gs.append(g)
            frs.append(fr)
            fgs.append(fg)
        return rs, gs, frs, fgs


def feature_loss(fmap_r, fmap_g):
    loss = 0
    for dr, dg in zip(fmap_r, fmap_g):
        for rl, gl in zip(dr, dg):
            loss = loss + torch.mean(torch.abs(rl.float().detach() - gl.float()))
    return loss * 2


def discriminator_loss(real, fake):
    loss = 0
    for dr, dg in zip(real, fake):
        loss = loss + torch.mean((1 - dr.float()) ** 2) + torch.mean(dg.float() ** 2)
    return loss


def generator_loss(fake):
    loss = 0
    for dg in fake:
        loss = loss + torch.mean((1 - dg.float()) ** 2)
    return loss


def kl_loss(z_p, logs_q, m_p, logs_p, z_mask):
    z_p, logs_q, m_p, logs_p, z_mask = (t.float() for t in (z_p, logs_q, m_p, logs_p, z_mask))
    kl = logs_p - logs_q - 0.5
    kl = kl + 0.5 * ((z_p - m_p) ** 2) * torch.exp(-2.0 * logs_p)
    return torch.sum(kl * z_mask) / torch.sum(z_mask)
