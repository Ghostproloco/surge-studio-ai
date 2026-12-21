"""Conversion de voz: audio de entrada -> voz del modelo elegido.

Pasos (mismo procedimiento que RVC para que los modelos suenen como en su
entorno original):
 1. Mezcla a mono, remuestreo a 16 kHz y filtro paso alto de 48 Hz
    (Butterworth de orden 5, sin desfase).
 2. F0 con RMVPE cada 10 ms, transposicion en semitonos y cuantizacion a
    256 valores mel.
 3. Caracteristicas de contenido con HuBERT (50 por segundo), mezcla
    opcional con el indice de entrenamiento (k=8, peso 1/d^2), duplicado a
    100 por segundo y proteccion de consonantes en los tramos sordos.
 4. Sintesis por trozos de ~38 s cortados en los puntos mas silenciosos,
    con 1 s de margen a cada lado que luego se descarta.
 5. Envolvente de volumen (mezcla entre la de entrada y la convertida) y
    remuestreo a la frecuencia pedida.
La salida tiene exactamente la duracion de la entrada.
"""
import math

import numpy as np
import torch
import torch.nn.functional as F
from scipy import signal

SR16 = 16000
WINDOW = 160
X_PAD, X_QUERY, X_CENTER, X_MAX = 1, 6, 38, 41
F0_MIN, F0_MAX = 50.0, 1100.0
_BH, _AH = signal.butter(N=5, Wn=48, btype="high", fs=SR16)


def resample(x, sr_in, sr_out):
    if sr_in == sr_out:
        return x.astype(np.float32)
    g = math.gcd(int(sr_in), int(sr_out))
    return signal.resample_poly(x, sr_out // g, sr_in // g).astype(np.float32)


def f0_to_coarse(f0):
    mel_min = 1127 * np.log(1 + F0_MIN / 700)
    mel_max = 1127 * np.log(1 + F0_MAX / 700)
    mel = 1127 * np.log(1 + f0 / 700)
    pos = mel > 0
    mel[pos] = (mel[pos] - mel_min) * 254 / (mel_max - mel_min) + 1
    mel[mel <= 1] = 1
    mel[mel > 255] = 255
    return np.rint(mel).astype(np.int64)


def frame_rms(x, sr):
    """RMS cada medio segundo (ventana de 1 s centrada, relleno con ceros),
    como librosa.feature.rms(frame_length=sr//2*2, hop_length=sr//2)."""
    fl, hop = sr // 2 * 2, sr // 2
    xp = np.pad(x, (fl // 2, fl // 2))
    n = 1 + (len(xp) - fl) // hop
    idx = np.arange(fl)[None, :] + hop * np.arange(n)[:, None]
    return np.sqrt(np.mean(xp[idx].astype(np.float64) ** 2, axis=1)).astype(np.float32)


def mix_rms(src16, out, out_sr, rate):
    """rate=1: volumen de la conversion; rate=0: envolvente de la entrada."""
    if rate >= 1.0 or len(out) == 0:
        return out
    r1 = torch.from_numpy(frame_rms(src16, SR16))[None, None]
    r2 = torch.from_numpy(frame_rms(out, out_sr))[None, None]
    r1 = F.interpolate(r1, size=len(out), mode="linear")[0, 0]
    r2 = F.interpolate(r2, size=len(out), mode="linear")[0, 0].clamp_min(1e-6)
    gain = torch.pow(r1, 1 - rate) * torch.pow(r2, rate - 1)
    return (out * gain.numpy()).astype(np.float32)


class Index:
    """Indice faiss de un modelo (.index): busca las caracteristicas de
    entrenamiento mas parecidas a las de la entrada."""

    def __init__(self, path=None, index=None):
        if index is None:
            import faiss  # solo si se usa un indice

            index = faiss.read_index(path)
        self.index = index
        self.big = self.index.reconstruct_n(0, self.index.ntotal)
        self.dim = self.index.d

    def blend(self, feats, rate):
        npy = feats[0].cpu().numpy().astype(np.float32)
        score, ix = self.index.search(npy, k=8)
        w = np.square(1 / np.maximum(score, 1e-12))
        w /= w.sum(axis=1, keepdims=True)
        npy = np.sum(self.big[ix] * w[:, :, None], axis=1)
        return torch.from_numpy(npy).unsqueeze(0).to(feats.device) * rate + (1 - rate) * feats


class Converter:
    def __init__(self, hubert, rmvpe, device="cpu"):
        self.hubert, self.rmvpe, self.device = hubert, rmvpe, device

    def f0(self, audio_pad, p_len, transpose, progress):
        """F0 por trozos de ~32 s con 0,64 s de contexto a cada lado."""
        hop = WINDOW
        chunk = 32 * 100  # tramas
        ctx = 64
        n_frames = len(audio_pad) // hop + 1
        out = np.zeros(n_frames, dtype=np.float64)
        starts = list(range(0, n_frames, chunk))
        for ci, s in enumerate(starts):
            e = min(n_frames, s + chunk)
            a0 = max(0, (s - ctx) * hop)
            a1 = min(len(audio_pad), (e + ctx) * hop)
            f = self.rmvpe.f0(audio_pad[a0:a1])
            off = s - a0 // hop
            seg = f[off : off + (e - s)]
            out[s : s + len(seg)] = seg
            progress((ci + 1) / len(starts))
        out = out[:p_len]
        if len(out) < p_len:
            out = np.pad(out, (0, p_len - len(out)))
        out = out * pow(2, transpose / 12)
        return f0_to_coarse(out.copy()), out.astype(np.float32)

    def vc(self, synth, version, sid, audio0, pitch, pitchf, index, index_rate, protect):
        wav = torch.from_numpy(audio0).float().view(1, -1).to(self.device)
        feats = self.hubert.extract(wav, version)
        has_f0 = pitch is not None
        if protect < 0.5 and has_f0:
            feats0 = feats.clone()
        if index is not None and index_rate > 0:
            feats = index.blend(feats, index_rate)
        feats = F.interpolate(feats.permute(0, 2, 1), scale_factor=2).permute(0, 2, 1)
        if protect < 0.5 and has_f0:
            feats0 = F.interpolate(feats0.permute(0, 2, 1), scale_factor=2).permute(0, 2, 1)
        p_len = audio0.shape[0] // WINDOW
        if feats.shape[1] < p_len:
            p_len = feats.shape[1]
        if has_f0:
            pitch, pitchf = pitch[:, :p_len], pitchf[:, :p_len]
        feats = feats[:, :p_len]
        if protect < 0.5 and has_f0:
            feats0 = feats0[:, :p_len]
            m = pitchf.clone()
            m[pitchf > 0] = 1
            m[pitchf < 1] = protect
            m = m.unsqueeze(-1)
            feats = feats * m + feats0 * (1 - m)
        lengths = torch.tensor([p_len], device=self.device).long()
        out = synth.infer(feats, lengths, pitch, pitchf, sid)
        return out[0, 0].float().cpu().numpy()

    def convert(self, audio, sr_in, synth, version, out_sr, transpose=0.0, index=None, index_rate=0.0, protect=0.33,
                rms_mix=0.25, speaker=0, seed=0, progress=None, cancelled=None):
        progress = progress or (lambda stage, v: None)
        cancelled = cancelled or (lambda: False)
        torch.manual_seed(seed)
        if audio.ndim == 2:
            audio = audio.mean(axis=1)
        n_in = len(audio)
        x = resample(audio, sr_in, SR16)
        x16_raw = x.copy()
        if len(x) < SR16 // 10:
            raise ValueError("El clip es demasiado corto (minimo 0,1 s).")
        x = signal.filtfilt(_BH, _AH, x).astype(np.float32)
        tgt = synth.sr
        t_pad, t_pad_tgt = SR16 * X_PAD, tgt * X_PAD
        t_pad2, t_query, t_center, t_max = t_pad * 2, SR16 * X_QUERY, SR16 * X_CENTER, SR16 * X_MAX
        audio_pad = np.pad(x, (WINDOW // 2, WINDOW // 2), mode="reflect")
        cuts = []
        if audio_pad.shape[0] > t_max:
            s = np.zeros_like(x)
            for i in range(WINDOW):
                s += np.abs(audio_pad[i : i - WINDOW])
            for t in range(t_center, x.shape[0], t_center):
                seg = s[t - t_query : t + t_query]
                cuts.append(t - t_query + int(np.argmin(seg)))
        audio_pad = np.pad(x, (t_pad, t_pad), mode="reflect")
        p_len = audio_pad.shape[0] // WINDOW
        sid = torch.tensor([int(speaker)], device=self.device).long()
        pitch = pitchf = None
        if synth.f0:
            c, f = self.f0(audio_pad, p_len, transpose, lambda v: progress("Detectando la entonacion", 0.25 * v))
            pitch = torch.from_numpy(c).unsqueeze(0).to(self.device)
            pitchf = torch.from_numpy(f).unsqueeze(0).to(self.device)
        if cancelled():
            raise KeyboardInterrupt
        pieces, s, t = [], 0, None
        bounds = [tt // WINDOW * WINDOW for tt in cuts]
        total = len(bounds) + 1
        for k, t in enumerate(bounds + [None]):
            if t is None:
                seg = audio_pad[s:] if bounds else audio_pad
                ps = slice(s // WINDOW, None) if bounds else slice(None)
            else:
                seg = audio_pad[s : t + t_pad2 + WINDOW]
                ps = slice(s // WINDOW, (t + t_pad2) // WINDOW)
            p = pitch[:, ps] if pitch is not None else None
            pf = pitchf[:, ps] if pitchf is not None else None
            y = self.vc(synth, version, sid, seg, p, pf, index, index_rate, protect)
            pieces.append(y[t_pad_tgt:-t_pad_tgt])
            if t is not None:
                s = t
            progress("Convirtiendo la voz", 0.25 + 0.7 * (k + 1) / total)
            if cancelled():
                raise KeyboardInterrupt
        out = np.concatenate(pieces).astype(np.float32)
        out = mix_rms(x16_raw, out, tgt, rms_mix)
        out = resample(out, tgt, out_sr)
        want = int(round(n_in * out_sr / sr_in))
        if len(out) < want:
            out = np.pad(out, (0, want - len(out)))
        progress("Terminando", 1.0)
        return out[:want]
