"""A que tempo va lo que se acaba de componer (RICJURAM STUDIOS).

La red que compone no siempre hace caso al tempo: pidiendo 140 puede escribir a 150. Se mira nada mas empezar, con el audio borroso que sale de
su partitura, para no gastar en tocar lo que no vale. Las cuentas son las de services/music_ai/music_free.cpp; solo piden NumPy."""
import numpy as np

SIZE, BANDS = 1024, 40


def hits(x, rate):
    """Los golpes: cuanto sube el sonido, banda a banda. Devuelve la curva y los segundos que hay entre punto y punto."""
    x = np.asarray(x, np.float32)
    x = x.mean(0) if x.ndim > 1 else x
    half = len(x) // 2
    x, rate = x[:2 * half].reshape(-1, 2).mean(1), rate / 2  # a la mitad: los golpes se oyen igual
    hop = int(rate / 188)
    if len(x) < 4 * rate:
        return np.zeros(0), hop / rate
    frames = np.lib.stride_tricks.sliding_window_view(np.pad(x, SIZE // 2), SIZE)[::hop]
    power = np.abs(np.fft.rfft(frames * np.hanning(SIZE), axis=1)) ** 2
    mel = lambda f: 2595 * np.log10(1 + f / 700)
    edge = 700 * (10 ** (np.linspace(mel(30), mel(0.45 * rate), BANDS + 2) / 2595) - 1) * SIZE / rate
    edge = np.maximum.accumulate(np.maximum(np.round(edge).astype(int), np.arange(1, BANDS + 3)))
    band = np.stack([power[:, edge[b]:edge[b + 2]].mean(1) for b in range(BANDS)], 1)
    band = np.log10(1 + 1e5 * band / max(band.max(), 1e-12))
    up = np.zeros(len(band))
    up[3:] = np.maximum(0, band[3:] - band[:-3]).sum(1)
    wide = np.ones(int(rate / hop)) / int(rate / hop)
    up = np.maximum(0, up - np.convolve(np.pad(up, len(wide) // 2, "edge"), wide, "same")[len(wide) // 2:][:len(up)])
    return up / max(np.sqrt((up ** 2).mean()), 1e-9), hop / rate


def tempo(x, rate, asked, within=0.12):
    """(pulsos por minuto, claridad) del audio, buscando cerca del pedido. Con menos de 4 de claridad no se sabe."""
    curve, step = hits(x, rate)
    if not len(curve) or asked <= 0:
        return 0.0, 0.0
    at = np.arange(len(curve)) * step
    curve = curve * np.hanning(len(curve))  # sin los bordes: un trozo corto no da picos falsos a los lados

    def score(b):
        return sum(w * abs(np.dot(curve, np.exp(-2j * np.pi * k * b / 60 * at))) for k, w in ((1, 1), (2, 1), (4, 1.5)))

    grid = asked * (1 + np.arange(-within, within, 0.001))
    all_ = np.array([score(b) for b in grid])
    best, h = float(grid[all_.argmax()]), asked * 0.001
    for _ in range(8):
        low, mid, high = score(best - h), score(best), score(best + h)
        bend = low - 2 * mid + high
        best += float(np.clip(0.5 * h * (low - high) / bend, -h, h)) if bend < 0 else 0
        h /= 2
    return best, float(all_.max() / (np.median(all_) + 1e-9))
