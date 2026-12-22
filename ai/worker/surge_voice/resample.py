"""Cambio de frecuencia de muestreo con calidad de estudio.

El filtro que scipy usa por defecto es corto: apaga los agudos desde el 84 % de la banda y deja tonos falsos a unos
-50 dB. Este es plano hasta el 91 % y rechaza mas de 100 dB, como el del programa (dsp/util/resampler).
"""
import functools
import math

import numpy as np

EDGE = 0.907  # hasta aqui, plano (de la Nyquist mas baja de las dos)
HALF = 76     # muestras a cada lado, a la frecuencia mas baja
BETA = 11.2   # ventana de Kaiser: unos 110 dB


@functools.lru_cache(maxsize=8)
def _taps(up, down):
    m = max(up, down)
    t = np.arange(-HALF * m, HALF * m + 1) / m
    cut = (1 + EDGE) / 2
    h = np.sinc(cut * t) * np.kaiser(len(t), BETA)
    return h / h.sum()


def resample(x, sr_in, sr_out, axis=-1):
    """x a sr_out, en float32. Sin retraso: la muestra n cae en n / sr_out segundos."""
    if int(sr_in) == int(sr_out):
        return np.asarray(x, dtype=np.float32)
    from scipy.signal import resample_poly

    g = math.gcd(int(sr_in), int(sr_out))
    up, down = int(sr_out) // g, int(sr_in) // g
    return resample_poly(np.asarray(x, dtype=np.float64), up, down, axis=axis, window=_taps(up, down)).astype(np.float32)
