"""Lectura y escritura de WAV sin dependencias externas (solo numpy).
Lee PCM de 16/24/32 bits y coma flotante de 32/64 bits; escribe coma
flotante de 32 bits."""
import struct

import numpy as np


def read_wav(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("No es un archivo WAV")
    pos, fmt, raw = 12, None, None
    while pos + 8 <= len(data):
        cid, size = data[pos : pos + 4], struct.unpack("<I", data[pos + 4 : pos + 8])[0]
        body = data[pos + 8 : pos + 8 + size]
        if cid == b"fmt ":
            tag, ch, sr, _, _, bits = struct.unpack("<HHIIHH", body[:16])
            if tag == 0xFFFE and len(body) >= 26:
                tag = struct.unpack("<H", body[24:26])[0]
            fmt = (tag, ch, sr, bits)
        elif cid == b"data":
            raw = body
        pos += 8 + size + (size & 1)
    if fmt is None or raw is None:
        raise ValueError("WAV sin bloques fmt/data")
    tag, ch, sr, bits = fmt
    if tag == 3 and bits == 32:
        x = np.frombuffer(raw[: len(raw) // 4 * 4], dtype="<f4").astype(np.float32)
    elif tag == 3 and bits == 64:
        x = np.frombuffer(raw[: len(raw) // 8 * 8], dtype="<f8").astype(np.float32)
    elif tag == 1 and bits == 16:
        x = np.frombuffer(raw[: len(raw) // 2 * 2], dtype="<i2").astype(np.float32) / 32768.0
    elif tag == 1 and bits == 24:
        b = np.frombuffer(raw[: len(raw) // 3 * 3], dtype=np.uint8).reshape(-1, 3).astype(np.int32)
        v = b[:, 0] | (b[:, 1] << 8) | (b[:, 2] << 16)
        v = np.where(v >= 1 << 23, v - (1 << 24), v)
        x = v.astype(np.float32) / float(1 << 23)
    elif tag == 1 and bits == 32:
        x = np.frombuffer(raw[: len(raw) // 4 * 4], dtype="<i4").astype(np.float32) / 2147483648.0
    else:
        raise ValueError("Formato WAV no admitido (código %d, %d bits)" % (tag, bits))
    n = len(x) // ch
    return x[: n * ch].reshape(n, ch), sr


def wav_info(path):
    """(frecuencia, tramas) leyendo solo la cabecera."""
    with open(path, "rb") as f:
        head = f.read(12)
        if head[:4] != b"RIFF" or head[8:12] != b"WAVE":
            raise ValueError("No es un archivo WAV")
        size_all = f.seek(0, 2)
        pos, rate, block = 12, 0, 0
        while pos + 8 <= size_all:
            f.seek(pos)
            cid, size = struct.unpack("<4sI", f.read(8))
            if cid == b"fmt ":
                _, _, rate, _, block = struct.unpack("<HHIIH", f.read(14))
            elif cid == b"data":
                if not rate or not block:
                    break
                return rate, min(size, size_all - pos - 8) // block
            pos += 8 + size + (size & 1)
    raise ValueError("WAV sin bloques fmt/data")


def write_wav_float(path, x, sr):
    x = np.asarray(x, dtype="<f4")
    if x.ndim == 1:
        x = x[:, None]
    ch = x.shape[1]
    raw = np.ascontiguousarray(x).tobytes()
    hdr = b"RIFF" + struct.pack("<I", 4 + 24 + 12 + 8 + len(raw)) + b"WAVE"
    hdr += b"fmt " + struct.pack("<IHHIIHH", 16, 3, ch, sr, sr * ch * 4, ch * 4, 32)
    hdr += b"fact" + struct.pack("<II", 4, x.shape[0])
    with open(path, "wb") as f:
        f.write(hdr + b"data" + struct.pack("<I", len(raw)) + raw)
