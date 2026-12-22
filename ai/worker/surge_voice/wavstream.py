"""WAV por tramos: leer y escribir audios de horas sin cargarlos enteros.

audio_io.read_wav lee el archivo completo, que esta bien para un clip pero no
para un video de tres horas. Aqui se lee solo el tramo pedido.

- Entrada: PCM de 8/16/24/32 bits y coma flotante de 32/64 bits, cabecera
  normal o extensible, RF64 (mas de 4 GB) y archivos cuya cabecera quedo sin
  tamano (0 o 0xFFFFFFFF, como los que se escriben al vuelo).
- Salida: PCM de 24 bits (menos de -140 dB de error y un cuarto menos de disco
  que coma flotante). La cabecera se actualiza en cada sync(): si el programa
  se cierra de golpe, el archivo sigue siendo un WAV valido, y al volver se
  corta por la ultima muestra confirmada y se sigue escribiendo.
"""
import os
import struct

import numpy as np


class WavError(ValueError):
    """Archivo que no es un WAV utilizable (el mensaje se ensena tal cual)."""


_UNKNOWN = (0, 0xFFFFFFFF)


def _parse(f, size):
    head = f.read(12)
    if len(head) < 12 or head[:4] not in (b"RIFF", b"RF64") or head[8:12] != b"WAVE":
        raise WavError("no es un archivo WAV")
    fmt, ds64, pos = None, None, 12
    while pos + 8 <= size:
        f.seek(pos)
        h = f.read(8)
        if len(h) < 8:
            break
        cid, n = h[:4], struct.unpack("<I", h[4:])[0]
        if cid == b"ds64":
            ds64 = struct.unpack("<QQ", f.read(16))[1]
        elif cid == b"fmt ":
            b = f.read(min(n, 40))
            if len(b) < 16:
                raise WavError("el WAV está dañado (cabecera incompleta)")
            tag, ch, sr, _, _, bits = struct.unpack("<HHIIHH", b[:16])
            if tag == 0xFFFE and len(b) >= 26:
                tag = struct.unpack("<H", b[24:26])[0]
            fmt = (tag, ch, sr, bits)
        elif cid == b"data":
            start = pos + 8
            left = size - start
            if n == 0xFFFFFFFF and ds64:
                n = ds64
            if n in _UNKNOWN or n > left:
                n = left  # cabecera sin tamano o archivo cortado: se usa lo que hay
            if fmt is None:
                raise WavError("el WAV está dañado (los datos van antes que el formato)")
            return fmt, start, n
        pos += 8 + n + (n & 1)
    raise WavError("el WAV está dañado (le faltan los datos de audio)" if fmt else "el WAV está dañado (sin formato)")


class WavReader:
    """Lector por tramos. read(inicio, muestras) -> float32 [n, canales] (n puede ser menor al final)."""

    def __init__(self, path):
        self.path = path
        self._f = open(path, "rb")
        try:
            size = os.fstat(self._f.fileno()).st_size
            (self.tag, self.channels, self.sr, self.bits), self._start, nbytes = _parse(self._f, size)
            ok = (self.tag == 1 and self.bits in (8, 16, 24, 32)) or (self.tag == 3 and self.bits in (32, 64))
            if not ok:
                raise WavError("el WAV usa una compresión que no se admite (código %d, %d bits)" % (self.tag, self.bits))
            if not 1 <= self.channels <= 32 or not 1000 <= self.sr <= 768000:
                raise WavError("el WAV está dañado (canales o frecuencia imposibles)")
            self._frame = self.channels * (self.bits // 8)
            self.frames = nbytes // self._frame
        except Exception:
            self._f.close()
            raise

    @property
    def seconds(self):
        return self.frames / self.sr

    def read(self, start, count):
        start = max(0, int(start))
        count = max(0, min(int(count), self.frames - start))
        if count == 0:
            return np.zeros((0, self.channels), np.float32)
        self._f.seek(self._start + start * self._frame)
        raw = self._f.read(count * self._frame)
        raw = raw[: len(raw) // self._frame * self._frame]
        if self.tag == 3:
            x = np.frombuffer(raw, "<f4" if self.bits == 32 else "<f8").astype(np.float32)
            # Un NaN suelto en un archivo danado se llevaria por delante todo el analisis.
            x = np.nan_to_num(x, copy=False, nan=0.0, posinf=0.0, neginf=0.0)
        elif self.bits == 16:
            x = np.frombuffer(raw, "<i2").astype(np.float32) / 32768.0
        elif self.bits == 8:
            x = (np.frombuffer(raw, np.uint8).astype(np.float32) - 128.0) / 128.0
        elif self.bits == 24:
            b = np.frombuffer(raw, np.uint8).reshape(-1, 3)
            v = np.zeros((len(b), 4), np.uint8)
            v[:, 1:] = b
            x = (v.reshape(-1).view("<i4") >> 8).astype(np.float32) / 8388608.0
        else:
            x = np.frombuffer(raw, "<i4").astype(np.float32) / 2147483648.0
        return x.reshape(-1, self.channels)

    def close(self):
        self._f.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()


def wav_info(path):
    with WavReader(path) as r:
        return {"sr": r.sr, "channels": r.channels, "frames": r.frames, "seconds": r.frames / r.sr, "bits": r.bits}


class WavWriter:
    """Escritor mono o multicanal en PCM de 24 bits. resume_frames: seguir un archivo por esa muestra."""

    HEAD = 44

    def __init__(self, path, sr, channels=1, resume_frames=None):
        self.path, self.sr, self.channels, self.frames = path, int(sr), channels, 0
        self._frame = 3 * channels
        self.clipped = 0
        if resume_frames:
            self._f = open(path, "r+b")
            size = os.fstat(self._f.fileno()).st_size
            want = self.HEAD + resume_frames * self._frame
            if size < want:
                self._f.close()
                raise WavError("falta audio en el archivo a medias")
            self._f.truncate(want)
            self._f.seek(want)
            self.frames = int(resume_frames)
        else:
            self._f = open(path, "wb")
            self._f.write(self._header())

    def _header(self):
        n = min(self.frames * self._frame, 0xFFFFFFFF - 64)
        return (b"RIFF" + struct.pack("<I", 36 + n) + b"WAVEfmt " +
                struct.pack("<IHHIIHH", 16, 1, self.channels, self.sr, self.sr * self._frame, self._frame, 24) +
                b"data" + struct.pack("<I", n))

    def write(self, x):
        """x: [n] o [n, canales] en coma flotante. Lo que pase de 1,0 se recorta (y se cuenta)."""
        x = np.asarray(x, np.float32).reshape(-1, self.channels)
        v = np.rint(x.reshape(-1).astype(np.float64) * 8388608.0)
        self.clipped += int(np.sum(np.abs(v) > 8388607))
        v = np.clip(v, -8388608, 8388607).astype("<i4")
        self._f.write(v.view(np.uint8).reshape(-1, 4)[:, :3].tobytes())
        self.frames += len(x)

    def sync(self):
        """Deja el archivo valido hasta aqui y lo manda al disco."""
        self._f.seek(0)
        self._f.write(self._header())
        self._f.seek(0, os.SEEK_END)
        self._f.flush()
        try:
            os.fsync(self._f.fileno())
        except OSError:
            pass

    def close(self):
        if not self._f.closed:
            self.sync()
            self._f.close()

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()
