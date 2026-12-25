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

Ese es el modo "clasico". El modo natural (por defecto) usa el mismo modelo
pero cuida lo que hacia que sonara a robot: ver natural.py.
"""
import time

import numpy as np
import torch
import torch.nn.functional as F
from scipy import signal

from . import natural as nat
from .resample import resample

SR16 = 16000
WINDOW = 160
X_PAD, X_QUERY, X_CENTER, X_MAX = 1, 6, 38, 41
F0_MIN, F0_MAX = 50.0, 1100.0
FADE = 0.04  # s: fundido entre trozos
NOISE = 0.66666  # cuanto varia la voz de una pasada a otra (el valor de RVC)
# modo natural: ruido real en lo sordo; dinamica de cada silaba; variacion; ondulacion que quita los tonos fijos; pasadas (natural.common; 0 = las
# que pueda el ordenador)
NATURAL = {"consonants": 0.5, "syllables": 0.5, "noise": nat.VARIATION, "wobble": nat.WOBBLE, "turns": 0}
SLOW = 0.5  # s de calculo por segundo de voz y pasada: con mas, generarla dos veces tardaria mas que escucharla
ONCE = "Para no tardar demasiado en este ordenador, la voz se genera de una sola pasada. Con una tarjeta NVIDIA se hacen tres y sale más limpia."
_BH, _AH = signal.butter(N=5, Wn=48, btype="high", fs=SR16)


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
            from .surgevoice import read_index_file  # solo si se usa un indice

            index = read_index_file(path)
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

    def blend_smooth(self, feats, rate):
        """Como blend(), pero sin tirones: los vecinos pesan segun lo cerca que estan de verdad del mejor (con 1/d^2
        un solo vecino casi identico se lleva todo el peso y salta de una trama a otra) y la correccion se suaviza
        en 100 ms."""
        npy = feats[0].cpu().numpy().astype(np.float32)
        score, ix = self.index.search(npy, k=8)
        ix = np.maximum(ix, 0)
        near = np.maximum(score[:, :1], 1e-6)
        w = np.exp(-(score - near) / (0.15 * near))
        w /= w.sum(axis=1, keepdims=True)
        delta = np.sum(self.big[ix] * w[:, :, None], axis=1) - npy
        return feats + rate * torch.from_numpy(nat.smooth_frames(delta, 5)).unsqueeze(0).to(feats.device)


class Converter:
    def __init__(self, hubert, rmvpe, device="cpu"):
        self.hubert, self.rmvpe, self.device = hubert, rmvpe, device
        self._turns, self.notice = {}, lambda message: None

    def turns(self, synth):
        """Cuantas veces se genera cada trozo (natural.common). Con tarjeta grafica, tres: casi no se nota en el tiempo. Con el procesador, dos si le da
        tiempo y, si no, una: se mide con medio segundo de voz. Se decide una vez y vale para todo el trabajo: que suene igual de principio a fin."""
        if self.device not in self._turns:
            many = 3 if str(self.device).startswith("cuda") else 2
            if self.device == "cpu":
                x, f0, g = torch.zeros(1, synth.dec.conv_pre.in_channels, 50), torch.full((1, 50), 200.0), synth.emb_g(torch.tensor([0])).unsqueeze(-1)
                with torch.no_grad():
                    for _ in range(2):  # la primera incluye preparativos
                        t = time.perf_counter()
                        synth.dec.by_parts(x, f0, g)
                        t = time.perf_counter() - t
                if t / 0.5 >= SLOW:
                    many = 1
                    self.notice(ONCE)
            self._turns[self.device] = many
        return self._turns[self.device]

    def track(self, audio_pad, p_len, progress, natural=False):
        """Tono (Hz) cada 10 ms, por trozos de ~32 s con 0,64 s de contexto a cada lado."""
        hop = WINDOW
        chunk = 32 * 100  # tramas
        ctx = 64
        n_frames = len(audio_pad) // hop + 1
        out = np.zeros(n_frames, dtype=np.float64)
        starts = list(range(0, n_frames, chunk))
        cents, power = [], []
        for ci, s in enumerate(starts):
            e = min(n_frames, s + chunk)
            a0 = max(0, (s - ctx) * hop)
            a1 = min(len(audio_pad), (e + ctx) * hop)
            off = s - a0 // hop
            if natural:
                c, w = nat.pitch_peaks(self.rmvpe.salience(audio_pad[a0:a1])[off : off + (e - s)])
                cents.append(c)
                power.append(w)
            else:
                seg = self.rmvpe.f0(audio_pad[a0:a1])[off : off + (e - s)]
                out[s : s + len(seg)] = seg
            progress((ci + 1) / len(starts))
        if natural:
            out = nat.tidy_pitch(nat.track_pitch(np.concatenate(cents), np.concatenate(power)))
        out = out[:p_len]
        if len(out) < p_len:
            out = np.pad(out, (0, p_len - len(out)))
        return out

    def vc(self, synth, version, sid, audio0, pitch, pitchf, index, index_rate, protect, natural=None, step=None, sung=None):
        """sung: el tono de la toma, con 0 en lo sordo; pitchf puede llevarlo unido de vocal a vocal, y ahi ya no se sabe que era sordo."""
        wav = torch.from_numpy(audio0).float().view(1, -1).to(self.device)
        feats = self.hubert.extract(wav, version)
        has_f0 = pitch is not None
        if protect < 0.5 and has_f0:
            feats0 = feats.clone()
        if index is not None and index_rate > 0:
            feats = index.blend(feats, index_rate) if natural is None else index.blend_smooth(feats, index_rate)
        feats = F.interpolate(feats.permute(0, 2, 1), scale_factor=2).permute(0, 2, 1)
        if protect < 0.5 and has_f0:
            feats0 = F.interpolate(feats0.permute(0, 2, 1), scale_factor=2).permute(0, 2, 1)
        p_len = audio0.shape[0] // WINDOW
        if feats.shape[1] < p_len:
            p_len = feats.shape[1]
        if has_f0:
            pitch, pitchf, sung = pitch[:, :p_len], pitchf[:, :p_len], sung[:, :p_len]
        feats = feats[:, :p_len]
        if protect < 0.5 and has_f0:
            feats0 = feats0[:, :p_len]
            m = sung.clone()
            m[sung > 0] = 1
            m[sung < 1] = protect
            if natural is not None:
                m = torch.from_numpy(nat.soft_protect(sung[0].cpu().numpy(), protect)).to(m)[None]
            m = m.unsqueeze(-1)
            feats = feats * m + feats0 * (1 - m)
        lengths = torch.tensor([p_len], device=self.device).long()
        if natural is None:
            return synth.infer(feats, lengths, pitch, pitchf, sid, NOISE, step)[0, 0].float().cpu().numpy()
        sway = nat.wobble(p_len, natural["wobble"]) if has_f0 else np.zeros(0)
        if sway.any():
            pitchf = pitchf * (1 + torch.from_numpy(sway).to(pitchf))
        shifts = [int(round(ms * synth.sr / 1000)) for ms in nat.SHIFTS[natural["turns"] if has_f0 else 1]]
        out = synth.infer(feats, lengths, pitch, pitchf, sid, natural["noise"], step, shifts)[:, 0].float().cpu().numpy()
        out = nat.common(out, sung[0].cpu().numpy(), synth.sr // 100) if len(out) > 1 else out[0]
        return nat.steady(out, sway, synth.sr // 100) if sway.any() else out

    def prepare(self, audio, sr_in, f0=True, natural=None, progress=None, pad=X_PAD):
        """Lo que solo depende de la toma (nivel, donde hay voz, tono): sirve para varias conversiones. `pad`: segundos de
        margen a cada lado; con menos se tarda menos, si la toma ya trae silencio en las puntas."""
        if audio.ndim == 2:
            audio = audio.mean(axis=1)
        x = resample(audio, sr_in, SR16)
        if len(x) < SR16 // 10:
            raise ValueError("El clip es demasiado corto (mínimo 0,1 s).")
        take = {"audio": audio, "sr": sr_in, "x16": x, "act": None, "pitch": None, "natural": natural is not None,
                "margin": int(round(pad * 100))}  # tramas de 10 ms
        x = signal.filtfilt(_BH, _AH, x).astype(np.float32)
        if natural is not None:
            take["act"] = nat.activity(x)
            x = nat.level_ride(x)
        take["x"] = x
        take["pad"] = np.pad(x, (WINDOW * take["margin"],) * 2, mode="reflect")
        if f0:
            progress = progress or (lambda v: None)
            progress(0.0)  # que se vea en que esta desde el principio
            take["pitch"] = self.track(take["pad"], len(take["pad"]) // WINDOW, progress, natural is not None)
        return take

    @staticmethod
    def sung(take):
        """Tono de la toma sin los margenes."""
        return take["pitch"][take["margin"] : len(take["pitch"]) - take["margin"]]

    def convert(self, audio, sr_in, synth, version, out_sr, transpose=0.0, index=None, index_rate=0.0, protect=0.33,
                rms_mix=0.25, speaker=0, seed=0, progress=None, cancelled=None, natural=None, voice_range=None):
        """natural: None = modo clasico (igual que RVC); {} o ajustes = modo natural (consonants, syllables, noise).
        transpose: semitonos, o "auto" / "auto_free" para llevar la toma al registro `voice_range` de la voz por octavas
        o por semitonos. Lo que se uso queda en self.used."""
        progress = progress or (lambda stage, v: None)
        take = self.prepare(audio, sr_in, synth.f0, natural, lambda v: progress("Escuchando la entonación", 0.25 * v))
        self.used = {"transpose": 0.0, "take_range": None}
        if synth.f0:
            if transpose in ("auto", "auto_free"):
                transpose = nat.best_shift(self.sung(take), voice_range, 12 if transpose == "auto" else 1)
            self.used = {"transpose": float(transpose), "take_range": nat.pitch_range(self.sung(take))}
        return self.render(take, synth, version, out_sr, transpose, index, index_rate, protect, rms_mix, speaker, seed,
                           lambda stage, v: progress(stage, 0.25 + 0.75 * v), cancelled, natural)

    def render(self, take, synth, version, out_sr, transpose=0.0, index=None, index_rate=0.0, protect=0.33, rms_mix=0.25,
               speaker=0, seed=0, progress=None, cancelled=None, natural=None):
        """Convierte una toma ya preparada. `transpose` en semitonos."""
        progress = progress or (lambda stage, v: None)
        cancelled = cancelled or (lambda: False)
        if take["natural"] != (natural is not None):
            raise ValueError("La toma se preparo para otro modo.")
        if natural is not None:
            natural = dict(NATURAL, **natural)
            many = int(natural["turns"]) or (self.turns(synth) if synth.f0 else 1)
            natural["turns"] = max((k for k in nat.SHIFTS if k <= many), default=1)
        torch.manual_seed(seed)
        x, audio_pad, sr_in, act = take["x"], take["pad"], take["sr"], take["act"]
        tgt = synth.sr
        t_pad, t_pad_tgt = WINDOW * take["margin"], tgt // 100 * take["margin"]
        t_pad2, t_query, t_center, t_max = t_pad * 2, SR16 * X_QUERY, SR16 * X_CENTER, SR16 * X_MAX
        cuts = []
        if x.shape[0] + WINDOW // 2 * 2 > t_max:
            wide = np.pad(x, (WINDOW // 2, WINDOW // 2), mode="reflect")
            s = np.zeros_like(x)
            for i in range(WINDOW):
                s += np.abs(wide[i : i - WINDOW])
            for t in range(t_center, x.shape[0], t_center):
                seg = s[t - t_query : t + t_query]
                cuts.append(t - t_query + int(np.argmin(seg)))
        p_len = audio_pad.shape[0] // WINDOW
        sid = torch.tensor([int(speaker)], device=self.device).long()
        pitch = pitchf = sung = None
        if synth.f0:
            f = take["pitch"] * pow(2, float(transpose) / 12)
            sung = torch.from_numpy(f.astype(np.float32)).unsqueeze(0).to(self.device)
            f = nat.bridge(f) if synth.line else f
            pitch = torch.from_numpy(f0_to_coarse(f.copy())).unsqueeze(0).to(self.device)
            pitchf = torch.from_numpy(f.astype(np.float32)).unsqueeze(0).to(self.device)
        if cancelled():
            raise KeyboardInterrupt
        pieces, s, t = [], 0, None
        half = int(tgt * FADE) // 2 if natural is not None else 0  # cada trozo se pasa un poco para fundirlo con el siguiente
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
            pf, ps = (pitchf[:, ps], sung[:, ps]) if pitchf is not None else (None, None)

            progress("Convirtiendo la voz", 0.94 * k / total)

            def step(v, k=k):  # escuchar lo que se dice es una decima parte del trabajo; lo demas, generar la voz
                progress("Convirtiendo la voz", 0.94 * (k + 0.1 + 0.9 * v) / total)
                if cancelled():
                    raise KeyboardInterrupt

            y = self.vc(synth, version, sid, seg, p, pf, index, index_rate, protect, natural, step, ps)
            pieces.append(y[t_pad_tgt - (half if k else 0) : len(y) - t_pad_tgt + (half if t is not None else 0)])
            if t is not None:
                s = t
        want = int(round(len(take["audio"]) * out_sr / sr_in))
        if natural is None:
            out = np.concatenate(pieces).astype(np.float32)
            out = mix_rms(take["x16"], out, tgt, rms_mix)
            out = resample(out, tgt, out_sr)
        else:
            out = resample(nat.join(pieces, 2 * half), tgt, out_sr)
            if synth.f0 and natural["consonants"] > 0:
                src = resample(take["audio"], sr_in, out_sr)
                m = min(len(src), len(out))
                f = sung[0].cpu().numpy()[take["margin"] : p_len - take["margin"]]
                out[:m] = nat.real_consonants(out[:m], src[:m], out_sr, f, natural["consonants"], tgt, act)
            keep = 1.0 - rms_mix
            out = nat.follow_dynamics(out, out_sr, take["x16"], keep, keep * natural["syllables"], act)
        if len(out) < want:
            out = np.pad(out, (0, want - len(out)))
        progress("Terminando", 1.0)
        return out[:want]

