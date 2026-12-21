"""Genera audio sintetico para pruebas (sin material del usuario).

Uso: python3 make_fixtures.py <carpeta>
Crea: Instrumental (44,1 kHz estereo), Voz principal (48 kHz mono) y un adlib corto.
"""
import os
import sys
import wave

import numpy as np


def save(path, data, sr):
    data = np.clip(data, -1, 1)
    if data.ndim == 1:
        data = data[:, None]
    pcm = (data * 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(pcm.shape[1])
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(pcm.tobytes())


def main(out):
    os.makedirs(out, exist_ok=True)
    beat = 60 / 90.0
    sr = 44100
    t = np.arange(int(sr * beat * 32)) / sr
    left = np.zeros_like(t)
    right = np.zeros_like(t)
    chords = [[130.81, 164.81, 196.0], [110.0, 130.81, 164.81], [87.31, 110.0, 130.81], [98.0, 123.47, 146.83]]
    for i, ch in enumerate(chords * 2):
        s0, s1 = int(i * 4 * beat * sr), int((i + 1) * 4 * beat * sr)
        tt = t[s0:s1] - t[s0]
        env = np.minimum(1, tt * 20) * np.exp(-tt * 0.4)
        for k, f in enumerate(ch):
            x = 0.1 * np.sin(2 * np.pi * f * tt) * env
            left[s0:s1] += x * (1.0 if k != 2 else 0.6)
            right[s0:s1] += x * (1.0 if k != 0 else 0.6)
    for b in range(32):
        s0 = int(b * beat * sr)
        tt = np.arange(int(0.25 * sr)) / sr
        kick = 0.5 * np.sin(2 * np.pi * (50 + 80 * np.exp(-tt * 30)) * tt) * np.exp(-tt * 12)
        left[s0:s0 + len(kick)] += kick
        right[s0:s0 + len(kick)] += kick
    save(os.path.join(out, "Instrumental 90bpm.wav"), np.stack([left, right], 1), sr)

    sr = 48000
    t = np.arange(int(sr * beat * 32)) / sr
    v = np.zeros_like(t)
    for st, f, ln in [(2, 261.63, 3), (6, 293.66, 2), (9, 329.63, 4), (18, 349.23, 2), (21, 329.63, 3), (25, 293.66, 5)]:
        s0, n = int(st * beat * sr), int(ln * beat * sr)
        tt = np.arange(n) / sr
        ph = 2 * np.pi * np.cumsum(f * (1 + 0.01 * np.sin(2 * np.pi * 5.5 * tt))) / sr
        env = np.minimum(1, tt * 15) * np.minimum(1, (ln * beat - tt) * 8)
        v[s0:s0 + n] += 0.4 * env * (np.sin(ph) + 0.3 * np.sin(2 * ph) + 0.15 * np.sin(3 * ph))
    save(os.path.join(out, "Voz principal.wav"), v, sr)
    tt = np.arange(int(sr * 1.5)) / sr
    save(os.path.join(out, "Adlib armonia.wav"), 0.4 * np.sin(2 * np.pi * 440 * tt * (1 + 0.2 * tt)) * np.exp(-tt * 2), sr)


if __name__ == "__main__":
    main(sys.argv[1])
