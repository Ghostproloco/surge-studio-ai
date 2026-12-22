"""Abre cualquier audio o vídeo corriente y lo pasa a WAV de 32 bits flotante, por trozos.

Usa PyAV (paquete «av»), que trae dentro las bibliotecas de FFmpeg: no hace falta instalar ningún programa aparte.
No cambia la frecuencia de muestreo si no se pide; lo que venga en mono sale en mono y todo lo demás en estéreo. Un
vídeo de tres horas ocupa en memoria lo mismo que uno de un minuto: cada trozo se escribe y se olvida.

  probe(ruta)                     códec, frecuencia, canales, duración
  blocks(ruta, ...)               generador de trozos de audio (muestras x canales, float32)
  decode(ruta, salida.wav, ...)   lo mismo, escrito en un WAV, con progreso y cancelable"""
import errno
import os
import struct
import time
from pathlib import Path

import av
import numpy as np

from .links_errors import LinkError, check_room, time_text

# Solo contenedores de audio y vídeo. Fuera quedan los que en realidad son listas de otros archivos o direcciones
# (m3u8, concat, sdp...): un archivo bajado no debe poder abrir otros.
CONTAINERS = ("aac,ac3,aiff,amr,ape,asf,au,avi,caf,dts,eac3,flac,flv,loas,matroska,mov,mp3,mpeg,mpegts,mpc,mpc8,ogg,"
              "opus,rm,tta,w64,wav,webm,wv")
MAX_BAD_PACKETS = 50        # tantos trozos ilegibles seguidos y se deja de insistir
_LOOK_EVERY = 16 << 20      # cada tantos bytes escritos se mira si sigue quedando sitio en el disco
_RIFF_LIMIT = 0xFFFFFFFF    # un WAV normal no puede pasar de 4 GB; a partir de ahí se escribe RF64


def _open(path):
    if not os.path.isfile(path):
        raise LinkError("missing_file", path, name=os.path.basename(str(path)))
    try:
        # Path (y no texto) para que nunca se tome por una dirección de internet.
        return av.open(Path(path), container_options={"protocol_whitelist": "file", "format_whitelist": CONTAINERS})
    except PermissionError as e:
        raise LinkError("cannot_read", e, name=os.path.basename(str(path))) from e
    except (av.error.FFmpegError, ValueError, OSError) as e:
        raise LinkError("decode", e) from e


def _audio_stream(container):
    stream = container.streams.best("audio")
    if stream is None:
        raise LinkError("no_audio")
    for other in container.streams:
        if other.index != stream.index:
            other.discard = av.stream.Discard.all  # ni se lee la imagen
    return stream


def _length(container, stream):
    """Segundos según el archivo; None si no lo dice."""
    if stream.duration and stream.time_base:
        return float(stream.duration * stream.time_base)
    if container.duration:
        return container.duration / av.time_base
    return None


def _guessed(container):
    return "bitrate" in str(container.duration_estimation_method).lower()


def probe(path):
    """Datos del audio sin decodificarlo entero. Lanza LinkError si no se puede abrir o no tiene sonido."""
    with _open(path) as container:
        stream = _audio_stream(container)
        first = next(_frames(container, stream, {"bad": 0}, None), None)
        if first is None:
            raise LinkError("decode", "sin audio legible")
        seconds = _length(container, stream)
        return {
            "container": container.format.name.split(",")[0], "codec": stream.codec_context.codec.canonical_name,
            # Las del primer trozo ya decodificado: en AAC-HE la cabecera anuncia la mitad de la frecuencia real.
            "sample_rate": first.sample_rate, "channels": first.layout.nb_channels,
            # estimated: el archivo no dice cuánto dura y se ha calculado por lo que ocupa; puede bailar bastante.
            "seconds": round(seconds, 3) if seconds else None, "estimated": _guessed(container),
            "bytes": os.path.getsize(path), "has_video": any(s.type == "video" and not _is_cover(s)
                                                             for s in container.streams),
        }


def _is_cover(stream):
    return bool(getattr(stream, "disposition", 0) & av.stream.Disposition.attached_pic)


def _frames(container, stream, state, cancel):
    """Trozos decodificados. Lo que no se puede leer se salta y se cuenta, como hace cualquier reproductor."""
    streak = 0
    packets = container.demux(stream)
    while True:
        if cancel and cancel():
            raise LinkError("cancelled")
        try:
            packet = next(packets)
        except StopIteration:
            return
        except av.error.FFmpegError as e:  # archivo cortado: vale lo que se haya leído hasta aquí
            state["cut"] = str(e)
            return
        state["position"] = packet.pos if packet.pos is not None else state.get("position")
        try:
            frames = packet.decode()
        except av.error.FFmpegError as e:
            state["bad"] += 1
            state["error"] = str(e)
            streak += 1
            if streak >= MAX_BAD_PACKETS:
                state["cut"] = str(e)
                return
            continue
        if frames:
            streak = 0
        yield from frames


def blocks(path, sample_rate=0, channels=0, cancel=None, state=None):
    """Va dando el audio en trozos float32 de forma (muestras, canales). sample_rate=0 y channels=0 conservan los del
    original (con más de dos canales se mezcla a estéreo). state recibe la frecuencia, los canales, la duración y
    cuántos trozos estaban dañados."""
    state = state if state is not None else {}
    state["bad"] = 0
    with _open(path) as container:
        stream = _audio_stream(container)
        state["seconds"], state["size"] = _length(container, stream), os.path.getsize(path)
        state["guessed"] = _guessed(container)
        resampler = shape = None
        for frame in _frames(container, stream, state, cancel):
            now = (frame.format.name, frame.layout.name, frame.layout.nb_channels, frame.sample_rate)
            if now != shape:  # el primero, o una emisión que cambia de formato a mitad
                if resampler:
                    yield from _packed(resampler.resample(None), state["channels"])
                else:
                    state["sample_rate"] = int(sample_rate or frame.sample_rate)
                    state["channels"] = channels or (1 if frame.layout.nb_channels == 1 else 2)
                resampler = av.AudioResampler("flt", "mono" if state["channels"] == 1 else "stereo",
                                              state["sample_rate"], threads=1)
                shape = now
            frame.pts = None  # huecos y saltos de reloj no cuentan: solo importan las muestras
            yield from _packed(resampler.resample(frame), state["channels"])
        if resampler:
            yield from _packed(resampler.resample(None), state["channels"])


def _packed(frames, channels):
    for frame in frames:
        x = frame.to_ndarray().reshape(-1, channels)
        if x.size:
            if not np.isfinite(x).all():  # un archivo dañado no debe meter basura en el estudio
                x = np.nan_to_num(x, nan=0.0, posinf=0.0, neginf=0.0)
            yield x.astype("<f4", copy=False)


# ---------------------------------------------------------------- WAV por trozos

def wav_header(rate, channels, frames):
    """Cabecera de 92 bytes de un WAV float32. Reserva el sitio del bloque ds64 (JUNK en un WAV normal): si el audio
    acaba pasando de 4 GB, el mismo archivo se convierte en RF64 cambiando solo la cabecera."""
    data = frames * channels * 4
    riff = 4 + 36 + 24 + 12 + 8 + data
    big = riff > _RIFF_LIMIT
    head = (b"RF64" if big else b"RIFF") + struct.pack("<I", _RIFF_LIMIT if big else riff) + b"WAVE"
    head += (b"ds64" + struct.pack("<IQQQI", 28, riff, data, frames, 0)) if big else b"JUNK" + struct.pack("<I", 28) + bytes(28)
    head += b"fmt " + struct.pack("<IHHIIHH", 16, 3, channels, rate, rate * channels * 4, channels * 4, 32)
    head += b"fact" + struct.pack("<II", 4, min(frames, _RIFF_LIMIT))
    return head + b"data" + struct.pack("<I", _RIFF_LIMIT if big else data)


HEADER_BYTES = len(wav_header(48000, 2, 0))


def decode(path, out, sample_rate=0, max_seconds=0, progress=None, cancel=None):
    """Escribe el audio de path en out (WAV float32). progress(valor, segundos_que_faltan) unas cinco veces por
    segundo; cancel() se mira en cada trozo. Si algo falla o se cancela, no queda ningún archivo a medias."""
    if os.path.exists(out) and os.path.samefile(path, out):
        raise LinkError("cannot_write", "la salida es el propio original")
    try:
        with open(out, "wb") as f:
            return _write(f, path, out, sample_rate, max_seconds, progress, cancel)
    except BaseException as e:
        try:
            os.remove(out)
        except OSError:
            pass
        if isinstance(e, OSError) and not isinstance(e, av.error.FFmpegError):
            full = e.errno == errno.ENOSPC or getattr(e, "winerror", None) == 112
            raise LinkError("disk_full" if full else "cannot_write", e) from e
        raise


def _write(f, path, out, sample_rate, max_seconds, progress, cancel):
    state, frames, peak, start, last, looked = {}, 0, 0.0, time.monotonic(), 0.0, 0
    folder = os.path.dirname(os.path.abspath(out))
    f.write(bytes(HEADER_BYTES))
    for x in blocks(path, sample_rate, cancel=cancel, state=state):
        if not frames:
            _check_size(state, max_seconds, folder)
        f.write(x.tobytes())
        frames += len(x)
        # Hay archivos que no dicen cuánto duran, o que mienten, y otros programas también escriben: no basta con mirarlo
        # al empezar.
        if f.tell() - looked > _LOOK_EVERY:
            looked = f.tell()
            check_room(folder)
        peak = max(peak, float(np.abs(x).max()))
        if max_seconds and frames > (max_seconds + 1) * state["sample_rate"]:
            raise LinkError("too_long", minutes="más de lo permitido", limit=time_text(max_seconds))
        now = time.monotonic()
        if progress and now - last >= 0.2:
            last = now
            value = _fraction(state, frames)
            progress(round(value, 4), round((now - start) * (1 - value) / value) if value > 0.01 else None)
    if not frames:
        raise LinkError("decode", state.get("error") or state.get("cut") or "sin audio legible")
    f.seek(0)
    f.write(wav_header(state["sample_rate"], state["channels"], frames))
    if progress:
        progress(1.0, 0)
    return {"path": out, "sample_rate": state["sample_rate"], "channels": state["channels"], "frames": frames,
            "seconds": round(frames / state["sample_rate"], 3), "peak": round(peak, 6), "warnings": _warnings(state, frames, peak)}


def _fraction(state, frames):
    if state["seconds"]:
        return min(1.0, frames / state["sample_rate"] / state["seconds"])
    if state.get("position") and state["size"]:  # sin duración declarada: por dónde va leyendo el archivo
        return min(1.0, state["position"] / state["size"])
    return 0.0


def _check_size(state, max_seconds, folder):
    """Antes de escribir nada: ni pasarse del tope de duración ni empezar algo que no va a caber."""
    seconds = state["seconds"]
    if max_seconds and seconds and seconds > max_seconds + 1:
        raise LinkError("too_long", minutes=time_text(seconds), limit=time_text(max_seconds))
    check_room(folder, seconds * state["sample_rate"] * state["channels"] * 4 if seconds else None)


def _warnings(state, frames, peak):
    out = []
    if state["bad"]:
        out.append("El archivo tiene partes dañadas: se han saltado %d trozos que no se podían leer." % state["bad"])
    # Si la duración es una estimación (MP3 o AAC sin índice) puede bailar bastante; si la dice el archivo, no.
    expected = state["seconds"] or 0
    margin = max(2.0, expected * 0.02) if state["guessed"] else 0.5
    if state.get("cut") or expected - frames / state["sample_rate"] > margin:
        out.append("Al archivo le falta un trozo o está cortado: se ha aprovechado lo que se podía leer.")
    if peak < 1e-4:
        out.append("El audio está en silencio.")
    return out
