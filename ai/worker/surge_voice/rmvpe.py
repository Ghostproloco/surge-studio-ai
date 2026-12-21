"""RMVPE: estimacion robusta de la frecuencia fundamental (F0) de la voz.

Red U-Net profunda + GRU bidireccional sobre un espectrograma mel (128
bandas, 30-8000 Hz, salto de 10 ms a 16 kHz) que da 360 clases de 20
cents. Misma arquitectura y decodificacion que el modelo publico rmvpe.pt
(licencia MIT) para poder cargar sus pesos sin cambios.
"""
import numpy as np
import torch
import torch.nn.functional as F
from torch import nn


def mel_filterbank(sr=16000, n_fft=1024, n_mels=128, fmin=30.0, fmax=8000.0):
    """Banco de filtros mel triangular (escala HTK, normalizacion de area
    'slaney'), como librosa.filters.mel(..., htk=True)."""
    fft_freqs = np.linspace(0, sr / 2.0, 1 + n_fft // 2)

    def hz_to_mel(f):
        return 2595.0 * np.log10(1.0 + f / 700.0)

    def mel_to_hz(m):
        return 700.0 * (10.0 ** (m / 2595.0) - 1.0)

    mel_f = mel_to_hz(np.linspace(hz_to_mel(fmin), hz_to_mel(fmax), n_mels + 2))
    fdiff = np.diff(mel_f)
    ramps = mel_f[:, None] - fft_freqs[None, :]
    w = np.zeros((n_mels, 1 + n_fft // 2), dtype=np.float32)
    for i in range(n_mels):
        lower = -ramps[i] / fdiff[i]
        upper = ramps[i + 2] / fdiff[i + 1]
        w[i] = np.maximum(0.0, np.minimum(lower, upper))
    enorm = 2.0 / (mel_f[2 : n_mels + 2] - mel_f[:n_mels])
    w *= enorm[:, None]
    return w


class ConvBlockRes(nn.Module):
    def __init__(self, cin, cout, momentum=0.01):
        super().__init__()
        self.conv = nn.Sequential(
            nn.Conv2d(cin, cout, 3, 1, 1, bias=False),
            nn.BatchNorm2d(cout, momentum=momentum),
            nn.ReLU(),
            nn.Conv2d(cout, cout, 3, 1, 1, bias=False),
            nn.BatchNorm2d(cout, momentum=momentum),
            nn.ReLU(),
        )
        if cin != cout:
            self.shortcut = nn.Conv2d(cin, cout, 1)

    def forward(self, x):
        return self.conv(x) + (self.shortcut(x) if hasattr(self, "shortcut") else x)


class ResEncoderBlock(nn.Module):
    def __init__(self, cin, cout, kernel_size, n_blocks=1):
        super().__init__()
        self.conv = nn.ModuleList([ConvBlockRes(cin, cout)] + [ConvBlockRes(cout, cout) for _ in range(n_blocks - 1)])
        self.kernel_size = kernel_size
        if kernel_size is not None:
            self.pool = nn.AvgPool2d(kernel_size=kernel_size)

    def forward(self, x):
        for c in self.conv:
            x = c(x)
        if self.kernel_size is not None:
            return x, self.pool(x)
        return x


class Encoder(nn.Module):
    def __init__(self, cin, n_encoders, kernel_size, n_blocks, cout=16):
        super().__init__()
        self.bn = nn.BatchNorm2d(cin, momentum=0.01)
        self.layers = nn.ModuleList()
        for _ in range(n_encoders):
            self.layers.append(ResEncoderBlock(cin, cout, kernel_size, n_blocks))
            cin, cout = cout, cout * 2
        self.out_channel = cout

    def forward(self, x):
        skips = []
        x = self.bn(x)
        for layer in self.layers:
            t, x = layer(x)
            skips.append(t)
        return x, skips


class Intermediate(nn.Module):
    def __init__(self, cin, cout, n_inters, n_blocks):
        super().__init__()
        self.layers = nn.ModuleList(
            [ResEncoderBlock(cin, cout, None, n_blocks)] + [ResEncoderBlock(cout, cout, None, n_blocks) for _ in range(n_inters - 1)]
        )

    def forward(self, x):
        for layer in self.layers:
            x = layer(x)
        return x


class ResDecoderBlock(nn.Module):
    def __init__(self, cin, cout, stride, n_blocks=1):
        super().__init__()
        out_padding = (0, 1) if stride == (1, 2) else (1, 1)
        self.conv1 = nn.Sequential(
            nn.ConvTranspose2d(cin, cout, 3, stride, 1, output_padding=out_padding, bias=False),
            nn.BatchNorm2d(cout, momentum=0.01),
            nn.ReLU(),
        )
        self.conv2 = nn.ModuleList([ConvBlockRes(cout * 2, cout)] + [ConvBlockRes(cout, cout) for _ in range(n_blocks - 1)])

    def forward(self, x, skip):
        x = torch.cat((self.conv1(x), skip), dim=1)
        for c in self.conv2:
            x = c(x)
        return x


class Decoder(nn.Module):
    def __init__(self, cin, n_decoders, stride, n_blocks):
        super().__init__()
        self.layers = nn.ModuleList()
        for _ in range(n_decoders):
            self.layers.append(ResDecoderBlock(cin, cin // 2, stride, n_blocks))
            cin //= 2

    def forward(self, x, skips):
        for i, layer in enumerate(self.layers):
            x = layer(x, skips[-1 - i])
        return x


class DeepUnet(nn.Module):
    def __init__(self, kernel_size, n_blocks, en_de_layers=5, inter_layers=4, cin=1, en_out=16):
        super().__init__()
        self.encoder = Encoder(cin, en_de_layers, kernel_size, n_blocks, en_out)
        self.intermediate = Intermediate(self.encoder.out_channel // 2, self.encoder.out_channel, inter_layers, n_blocks)
        self.decoder = Decoder(self.encoder.out_channel, en_de_layers, kernel_size, n_blocks)

    def forward(self, x):
        x, skips = self.encoder(x)
        return self.decoder(self.intermediate(x), skips)


class BiGRU(nn.Module):
    def __init__(self, nin, nh, layers):
        super().__init__()
        self.gru = nn.GRU(nin, nh, num_layers=layers, batch_first=True, bidirectional=True)

    def forward(self, x):
        return self.gru(x)[0]


class E2E(nn.Module):
    def __init__(self, n_blocks=4, n_gru=1, kernel_size=(2, 2)):
        super().__init__()
        self.unet = DeepUnet(kernel_size, n_blocks)
        self.cnn = nn.Conv2d(16, 3, 3, padding=1)
        self.fc = nn.Sequential(BiGRU(3 * 128, 256, n_gru), nn.Linear(512, 360), nn.Dropout(0.25), nn.Sigmoid())

    def forward(self, mel):  # mel: [B, 128, T]
        x = mel.transpose(-1, -2).unsqueeze(1)
        x = self.cnn(self.unet(x)).transpose(1, 2).flatten(-2)
        return self.fc(x)


class RMVPE:
    HOP = 160  # 10 ms a 16 kHz

    def __init__(self, state_dict, device="cpu"):
        self.device = device
        self.model = E2E()
        self.model.load_state_dict(state_dict, strict=True)
        self.model.eval().to(device)
        self.mel_basis = torch.from_numpy(mel_filterbank()).to(device)
        self.window = torch.hann_window(1024).to(device)
        cents = 20 * np.arange(360) + 1997.3794084376191
        self.cents_mapping = np.pad(cents, (4, 4))

    @torch.no_grad()
    def mel(self, audio):
        spec = torch.stft(audio, n_fft=1024, hop_length=self.HOP, win_length=1024, window=self.window, center=True, return_complex=True)
        mag = spec.abs()
        return torch.log(torch.clamp(torch.matmul(self.mel_basis, mag), min=1e-5))

    @torch.no_grad()
    def salience(self, audio, chunk_frames=32 * 200):
        """Salida de la red [T, 360]. Se procesa por trozos de longitud
        multiplo de 32 para limitar memoria; la GRU ve cada trozo entero."""
        x = torch.from_numpy(np.ascontiguousarray(audio, dtype=np.float32)).to(self.device)[None]
        mel = self.mel(x)
        n = mel.shape[-1]
        pad = 32 * ((n - 1) // 32 + 1) - n
        if pad > 0:
            mel = F.pad(mel, (0, pad))
        out = self.model(mel)[0, :n]
        return out.float().cpu().numpy()

    def decode(self, sal, threshold=0.03):
        center = np.argmax(sal, axis=1) + 4
        sal_p = np.pad(sal, ((0, 0), (4, 4)))
        idx = center[:, None] + np.arange(-4, 5)[None, :]
        s = np.take_along_axis(sal_p, idx, axis=1)
        c = self.cents_mapping[idx]
        cents = (s * c).sum(1) / np.maximum(s.sum(1), 1e-12)
        cents[sal_p.max(axis=1) <= threshold] = 0
        f0 = 10 * (2 ** (cents / 1200))
        f0[f0 == 10] = 0
        return f0

    def f0(self, audio16k, threshold=0.03):
        return self.decode(self.salience(audio16k), threshold)
