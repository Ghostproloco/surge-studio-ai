"""Preparacion del dataset de entrenamiento (implementacion propia).

Para cada archivo de entrada (WAV que escribe la app):
 1. Mono, remuestreo a la frecuencia del modelo y filtro paso alto de
    48 Hz (Butterworth de orden 5), como RVC.
 2. Corte por silencios: RMS en ventanas de 20 ms cada 10 ms; silencio por
    debajo de -42 dBFS. Las zonas con sonido separadas por silencios de al
    menos 0,4 s forman fragmentos, con hasta 0,2 s del silencio de cada
    lado. Fragmentos con menos de 0,6 s de sonido se descartan.
 3. Trozos de 3,7 s que se solapan 0,3 s (el ultimo puede llegar a 4 s).
    Trozos de menos de 0,5 s se descartan.
 4. Se descartan los trozos saturados: 5 o mas rafagas de 3 muestras
    seguidas a 0,99 o mas del maximo (en la senal original).
 5. Normalizacion de cada trozo como RVC: x / pico * 0,675 + 0,25 * x.
 6. Se guarda a la frecuencia del modelo y a 16 kHz; despues F0 (RMVPE) y
    caracteristicas de contenido (HuBERT, capa 12).
Uno de cada 20 trozos se reserva para validacion (si hay 10 o mas).

Modo natural (`natural`): el tono se sigue como un camino (natural.py), sin
saltos de octava aunque quede algo de musica de fondo, y se anaden unos pocos
trozos con voz y silencio para que la voz aprenda tambien a callar.
"""
import json
import os

import numpy as np
from scipy import signal

from . import natural as nat
from .audio_io import read_wav, write_wav_float
from .autobase import replace
from .pipeline import SR16, f0_to_coarse, resample

SIL_DB = -42.0
MIN_GAP = 0.4
KEEP_SIL = 0.2
MIN_SOUND = 0.6
PER, OVERLAP = 3.7, 0.3
MIN_PIECE = 0.5
CLIP_LEVEL, CLIP_RUN, CLIP_RUNS = 0.99, 3, 5
NORM_MAX, NORM_ALPHA = 0.9, 0.75
VAL_EVERY = 20
QUIET = "silencio_"  # trozos anadidos para aprender a callar
QUIET_SHARE, QUIET_SECONDS = 0.04, 1.6


def frame_db(x, sr):
    hop, win = int(sr * 0.01), int(sr * 0.02)
    if len(x) < win:
        return np.full(1, -120.0), hop
    n = 1 + (len(x) - win) // hop
    idx = np.arange(win)[None, :] + hop * np.arange(n)[:, None]
    rms = np.sqrt(np.mean(x[idx].astype(np.float64) ** 2, axis=1))
    return 20 * np.log10(np.maximum(rms, 1e-6)), hop


def split_on_silence(x, sr):
    """Devuelve [(inicio, fin, segundos_con_sonido)] en muestras."""
    db, hop = frame_db(x, sr)
    loud = db > SIL_DB
    if not loud.any():
        return []
    regions, i, n = [], 0, len(loud)
    while i < n:
        if loud[i]:
            j = i
            while j < n and loud[j]:
                j += 1
            regions.append([i, j])
            i = j
        else:
            i += 1
    gap = int(round(MIN_GAP / 0.01))
    merged = [regions[0]]
    for a, b in regions[1:]:
        if a - merged[-1][1] < gap:
            merged[-1][1] = b
        else:
            merged.append([a, b])
    out = []
    keep = int(round(KEEP_SIL / 0.01))
    for k, (a, b) in enumerate(merged):
        prev_end = merged[k - 1][1] if k > 0 else 0
        next_start = merged[k + 1][0] if k + 1 < len(merged) else n
        s = max(prev_end, a - keep) if k > 0 else max(0, a - keep)
        e = min(next_start, b + keep)
        sound = float(np.sum(loud[a:b])) * 0.01
        out.append((s * hop, min(len(x), e * hop + int(sr * 0.02)), sound))
    return out


def pieces_of(chunk_len, sr):
    per, step, tail = int(PER * sr), int((PER - OVERLAP) * sr), int((PER + OVERLAP) * sr)
    out, start = [], 0
    while True:
        if chunk_len - start > tail:
            out.append((start, start + per))
            start += step
        else:
            out.append((start, chunk_len))
            break
    return [(a, b) for a, b in out if b - a >= int(MIN_PIECE * sr)]


def is_clipped(x):
    hot = (np.abs(x) >= CLIP_LEVEL).astype(np.int8)
    if hot.sum() < CLIP_RUN:
        return False
    d = np.diff(np.concatenate(([0], hot, [0])))
    lengths = np.flatnonzero(d == -1) - np.flatnonzero(d == 1)
    return int(np.sum(lengths >= CLIP_RUN)) >= CLIP_RUNS


def normalize(x):
    peak = float(np.max(np.abs(x))) if len(x) else 0.0
    if peak < 1e-4:
        return None
    return (x / peak * (NORM_MAX * NORM_ALPHA) + (1 - NORM_ALPHA) * x).astype(np.float32)


def prepare_audio(inputs, sr, out_dir, progress=lambda v: None, cancelled=lambda: False):
    """Pasos 1-5. Devuelve (lista de ids, informe)."""
    gt_dir, w16_dir = os.path.join(out_dir, "0_gt"), os.path.join(out_dir, "1_16k")
    os.makedirs(gt_dir, exist_ok=True)
    os.makedirs(w16_dir, exist_ok=True)
    bh, ah = signal.butter(N=5, Wn=48, btype="high", fs=sr)
    rep = {"files": len(inputs), "input_seconds": 0.0, "sound_seconds": 0.0, "kept_seconds": 0.0,
           "clipped_pieces": 0, "clipped_seconds": 0.0, "short_seconds": 0.0, "silent_files": 0,
           "unreadable": [], "pieces": 0, "chunks": {}}
    ids = []
    for fi, path in enumerate(inputs):
        if cancelled():
            raise KeyboardInterrupt
        try:
            audio, file_sr = read_wav(path)
        except Exception as e:
            rep["unreadable"].append({"file": os.path.basename(path), "error": str(e)[:120]})
            continue
        x = audio.mean(axis=1) if audio.ndim == 2 else audio
        x = resample(x, file_sr, sr)
        rep["input_seconds"] += len(x) / sr
        chunks = split_on_silence(x, sr)
        if not chunks:
            rep["silent_files"] += 1
        y = signal.lfilter(bh, ah, x).astype(np.float32)
        for ci, (s, e, sound) in enumerate(chunks):
            if sound < MIN_SOUND:
                rep["short_seconds"] += (e - s) / sr
                continue
            rep["sound_seconds"] += (e - s) / sr
            rep["chunks"]["%d_%d" % (fi, ci)] = round(s / sr, 2)  # donde empieza cada frase: asi se sabe luego de que cancion era
            for pi, (a, b) in enumerate(pieces_of(e - s, sr)):
                orig = x[s + a : s + b]
                if is_clipped(orig):
                    rep["clipped_pieces"] += 1
                    rep["clipped_seconds"] += (b - a) / sr
                    continue
                p = normalize(y[s + a : s + b])
                if p is None:
                    continue
                pid = "%03d_%03d_%02d" % (fi, ci, pi)
                write_wav_float(os.path.join(gt_dir, pid + ".wav"), p, sr)
                write_wav_float(os.path.join(w16_dir, pid + ".wav"), resample(p, sr, SR16), SR16)
                ids.append(pid)
                rep["kept_seconds"] += (b - a) / sr
        progress((fi + 1) / max(1, len(inputs)))
    rep["pieces"] = len(ids)
    for k in ("input_seconds", "sound_seconds", "kept_seconds", "clipped_seconds", "short_seconds"):
        rep[k] = round(rep[k], 2)
    return ids, rep


def split_ids(ids):
    if len(ids) < 10:
        return list(ids), []
    val = [p for i, p in enumerate(ids) if i % VAL_EVERY == VAL_EVERY // 2]
    return [p for p in ids if p not in set(val)], val


def add_silence(out_dir, train, sr):
    """Trozos nuevos hechos con voz del propio dataset seguida (o precedida) de silencio. Devuelve sus ids."""
    gt_dir, w16_dir = os.path.join(out_dir, "0_gt"), os.path.join(out_dir, "1_16k")
    if not train:
        return []
    count = min(len(train), max(2, int(round(len(train) * QUIET_SHARE))))
    fade, quiet = int(0.01 * sr), np.zeros(int(QUIET_SECONDS * sr), np.float32)
    out = []
    for i in range(count):
        x, _ = read_wav(os.path.join(gt_dir, train[i * len(train) // count] + ".wav"))
        x = x[: int(2.2 * sr), 0].copy()
        x[-fade:] *= np.linspace(1, 0, fade, dtype=np.float32)
        y = np.concatenate((quiet, x) if i % 2 else (x, quiet))
        pid = "%s%03d" % (QUIET, i)
        write_wav_float(os.path.join(gt_dir, pid + ".wav"), y, sr)
        write_wav_float(os.path.join(w16_dir, pid + ".wav"), resample(y, sr, SR16), SR16)
        out.append(pid)
    return out


def voice_range(out_dir, ids):
    """Registro de la voz entrenada (natural.pitch_range) a partir del tono ya extraido."""
    f = [np.load(os.path.join(out_dir, "2b_f0nsf", p + ".npy"), allow_pickle=False) for p in ids if not p.startswith(QUIET)]
    return nat.pitch_range(np.concatenate(f)) if f else None


def extract_features(out_dir, ids, hubert, rmvpe, device, progress=lambda stage, v: None, cancelled=lambda: False,
                     natural=False):
    import torch

    w16_dir = os.path.join(out_dir, "1_16k")
    dirs = {k: os.path.join(out_dir, k) for k in ("2a_f0", "2b_f0nsf", "3_feature768")}
    for d in dirs.values():
        os.makedirs(d, exist_ok=True)
    for i, pid in enumerate(ids):
        if cancelled():
            raise KeyboardInterrupt
        x, _ = read_wav(os.path.join(w16_dir, pid + ".wav"))
        x = x[:, 0]
        f0 = nat.tidy_pitch(nat.track_pitch(*nat.pitch_peaks(rmvpe.salience(x)))) if natural else rmvpe.f0(x)
        np.save(os.path.join(dirs["2a_f0"], pid + ".npy"), f0_to_coarse(f0.copy()), allow_pickle=False)
        np.save(os.path.join(dirs["2b_f0nsf"], pid + ".npy"), f0.astype(np.float32), allow_pickle=False)
        progress("Escuchando la entonación", (i + 1) / len(ids) * 0.5)
        with torch.no_grad():
            feats = hubert.extract(torch.from_numpy(x).float().view(1, -1).to(device), "v2")
        feats = feats[0].float().cpu().numpy()
        if not np.isfinite(feats).all():
            raise ValueError("HuBERT devolvió valores no válidos en %s" % pid)
        np.save(os.path.join(dirs["3_feature768"], pid + ".npy"), feats, allow_pickle=False)
        progress("Analizando el contenido de la voz", 0.5 + (i + 1) / len(ids) * 0.5)


def write_filelist(out_dir, sr_name, train, val, report):
    data = {"format": 1, "sample_rate": sr_name, "train": train, "val": val, "report": report}
    tmp = os.path.join(out_dir, "dataset.json.tmp")
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, ensure_ascii=True, indent=1)
    replace(tmp, os.path.join(out_dir, "dataset.json"))
    return data


def read_filelist(out_dir):
    with open(os.path.join(out_dir, "dataset.json"), "r", encoding="utf-8") as f:
        return json.load(f)
