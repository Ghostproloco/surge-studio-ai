"""HuBERT base (extractor de contenido) en PyTorch puro, sin fairseq.

Reproduce la red de fairseq que usa RVC (hubert_base.pt): extractor
convolucional con GroupNorm en la primera capa, proyeccion 512->768,
embebido posicional convolucional y 12 capas de transformador con la
normalizacion despues de cada bloque. RVC v2 toma la salida de la capa 12;
RVC v1 la de la capa 9 pasada por final_proj (768->256).
"""
import math

import torch
import torch.nn.functional as F
from torch import nn


def fold_weight_norm(sd, prefix, dim):
    """Convierte weight_g/weight_v (weight_norm) en un peso normal."""
    g = sd.pop(prefix + "weight_g").float()
    v = sd.pop(prefix + "weight_v").float()
    dims = [d for d in range(v.dim()) if d != dim]
    norm = v.pow(2).sum(dim=dims, keepdim=True).sqrt()
    sd[prefix + "weight"] = v * (g / norm)


class _Layer(nn.Module):
    def __init__(self, d=768, heads=12, ff=3072):
        super().__init__()
        self.heads = heads
        self.q_proj = nn.Linear(d, d)
        self.k_proj = nn.Linear(d, d)
        self.v_proj = nn.Linear(d, d)
        self.out_proj = nn.Linear(d, d)
        self.self_attn_layer_norm = nn.LayerNorm(d)
        self.fc1 = nn.Linear(d, ff)
        self.fc2 = nn.Linear(ff, d)
        self.final_layer_norm = nn.LayerNorm(d)

    def forward(self, x):  # x: [B, T, D]
        b, t, d = x.shape
        h = self.heads
        q = self.q_proj(x).view(b, t, h, d // h).transpose(1, 2)
        k = self.k_proj(x).view(b, t, h, d // h).transpose(1, 2)
        v = self.v_proj(x).view(b, t, h, d // h).transpose(1, 2)
        a = F.scaled_dot_product_attention(q, k, v)
        a = a.transpose(1, 2).reshape(b, t, d)
        x = self.self_attn_layer_norm(x + self.out_proj(a))
        x = self.final_layer_norm(x + self.fc2(F.gelu(self.fc1(x))))
        return x


class HubertBase(nn.Module):
    def __init__(self):
        super().__init__()
        convs = [(512, 10, 5)] + [(512, 3, 2)] * 4 + [(512, 2, 2)] * 2
        self.convs = nn.ModuleList()
        cin = 1
        for c, k, s in convs:
            self.convs.append(nn.Conv1d(cin, c, k, s, bias=False))
            cin = c
        self.gn = nn.GroupNorm(512, 512)
        self.layer_norm = nn.LayerNorm(512)
        self.post_extract_proj = nn.Linear(512, 768)
        self.pos_conv = nn.Conv1d(768, 768, 128, padding=64, groups=16)
        self.enc_layer_norm = nn.LayerNorm(768)
        self.layers = nn.ModuleList([_Layer() for _ in range(12)])
        self.final_proj = nn.Linear(768, 256)

    @staticmethod
    def remap(sd):
        """Nombres de fairseq -> nombres de este modulo."""
        sd = {k: v.float() for k, v in sd.items()}
        fold_weight_norm(sd, "encoder.pos_conv.0.", 2)
        out = {}
        for k, v in sd.items():
            if k.startswith("feature_extractor.conv_layers."):
                parts = k.split(".")
                i, j = int(parts[2]), int(parts[3])
                if j == 0:
                    out["convs.%d.weight" % i] = v
                elif i == 0 and j == 2:
                    out["gn." + parts[4]] = v
            elif k.startswith("encoder.pos_conv.0."):
                out["pos_conv." + k.split(".")[-1]] = v
            elif k.startswith("encoder.layer_norm."):
                out["enc_layer_norm." + k.split(".")[-1]] = v
            elif k.startswith("encoder.layers."):
                parts = k.split(".")
                rest = ".".join(parts[3:]).replace("self_attn.", "")
                out["layers.%s.%s" % (parts[2], rest)] = v
            elif k.split(".")[0] in ("layer_norm", "post_extract_proj", "final_proj"):
                out[k] = v
        return out

    @torch.no_grad()
    def extract(self, wav, version="v2"):
        """wav: [1, N] a 16 kHz -> caracteristicas [1, T, 768|256] (50 por segundo)."""
        x = wav.unsqueeze(1)
        for i, conv in enumerate(self.convs):
            x = conv(x)
            if i == 0:
                x = self.gn(x)
            x = F.gelu(x)
        x = self.layer_norm(x.transpose(1, 2))
        x = self.post_extract_proj(x)
        pc = self.pos_conv(x.transpose(1, 2))[:, :, :-1]
        x = x + F.gelu(pc).transpose(1, 2)
        x = self.enc_layer_norm(x)
        n = 12 if version == "v2" else 9
        for layer in self.layers[:n]:
            x = layer(x)
        if version != "v2":
            x = self.final_proj(x)
        return x
