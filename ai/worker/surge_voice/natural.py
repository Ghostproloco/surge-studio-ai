"""Lo que hace que una voz convertida suene a persona y no a robot.

Cada funcion arregla una causa concreta, medida por separado (ver
docs/VOICE_LAB.md):
 - level_ride(): el analisis de contenido se normaliza con todo el trozo; si
   una frase va floja y la siguiente fuerte, la floja pierde claridad. Se
   igualan antes de analizar y despues se devuelve la dinamica original.
 - track_pitch() / tidy_pitch(): sigue el tono como un camino en el tiempo en
   vez de elegir el maximo de cada trama: sin gallos ni saltos de octava, sin
   huecos de una o dos tramas y sin tonos inventados en los ruidos.
 - soft_protect(): los pasos entre vocal y consonante son graduales.
 - Index.blend_smooth() (pipeline.py): el indice corrige poco a poco, no a
   tirones cada 20 ms.
 - best_shift(): cada voz suena bien en el registro en que se entreno; elige
   cuanto subir o bajar la toma para caer en el (por octavas, para no salirse
   del tono de la cancion).
 - wobble() / steady(): el sintetizador deja tonos fijos que no siguen a la
   voz (el timbre "metalico"); se quitan sintetizando con el tono ondulado y
   deshaciendo despues esa ondulacion.
 - common(): esas mismas capas dejan copias flojas de cada armonico a los
   lados; generando la voz dos o tres veces y quedandose con lo comun, se van.
 - real_consonants(): respiraciones y consonantes sordas llevan el ruido de
   verdad de la toma, con el color de la voz nueva.
 - follow_dynamics(): la fuerza de cada silaba, y silencio donde no hay voz.
"""
import numpy as np
from scipy import signal

HOP = 160  # 10 ms a 16 kHz
CENTS = 20 * np.arange(360) + 1997.3794084376191  # rejilla de RMVPE


# ---- Nivel ----

def frame_level(x, hop, win):
    """Nivel (dB RMS) cada `hop` muestras, con ventana `win` centrada."""
    c = np.concatenate(([0.0], np.cumsum(np.asarray(x, np.float64) ** 2)))
    n = len(x) // hop + 1
    mid = np.arange(n) * hop
    a, b = np.clip(mid - win // 2, 0, len(x)), np.clip(mid + win // 2, 0, len(x))
    return 10 * np.log10((c[b] - c[a]) / np.maximum(b - a, 1) + 1e-12)


def _hann(n):
    n = max(1, int(n)) | 1
    w = np.hanning(n + 2)[1:-1]
    return w / w.sum()


def _smooth(v, n):
    w = _hann(n)
    if len(w) == 1:
        return np.asarray(v, np.float64)
    return np.convolve(np.pad(v, len(w) // 2, mode="edge"), w, "valid")


def activity(x16):
    """0..1 por trama de 10 ms: hay voz o respiracion (1) o solo fondo (0). El umbral se adapta al ruido de la toma."""
    db = frame_level(x16, HOP, 480)
    top = np.percentile(db, 98)
    floor = np.percentile(db, 8)
    thr = max(top - 52.0, min(floor + 9.0, top - 30.0), -72.0)
    on = db > thr
    # abre 30 ms antes y cierra 80 ms despues, para no comerse ataques ni colas
    return _smooth(_dilate(on, 3, 8).astype(float), 5)


def _dilate(on, before, after):
    out = on.copy()
    idx = np.flatnonzero(on)
    if len(idx) == 0:
        return out
    d = np.zeros(len(on) + 1, np.int64)
    np.add.at(d, np.maximum(idx - before, 0), 1)
    np.add.at(d, np.minimum(idx + after + 1, len(on)), -1)
    return np.cumsum(d[:-1]) > 0


def level_ride(x16, target=-22.0, up=24.0, down=12.0):
    """Lleva cada frase a un nivel parecido (cambios lentos). Devuelve la senal igualada."""
    db = frame_level(x16, HOP, 6400)  # 400 ms: nivel de la frase, no de la silaba
    act = activity(x16) > 0.5
    if not act.any():
        return x16.astype(np.float32)
    g = np.clip(target - db, -down, up)
    t = np.arange(len(db))
    g = np.interp(t, t[act], g[act])  # en las pausas, la ganancia de alrededor: no sube el ruido
    g = _smooth(g, 41)
    gain = 10 ** (np.interp(np.arange(len(x16)) / HOP, t, g) / 20)
    y = x16 * gain
    peak = np.max(np.abs(y)) if len(y) else 0.0
    if peak > 0.99:
        y = y * (0.99 / peak)
    return y.astype(np.float32)


# ---- Tono ----

def pitch_peaks(sal, k=5, least=0.008):
    """Los `k` picos de cada trama de RMVPE [T, 360]: posicion fina en cents y fuerza."""
    n = len(sal)
    p = np.pad(sal, ((0, 0), (1, 1)), constant_values=-1)
    top = (p[:, 1:-1] >= p[:, :-2]) & (p[:, 1:-1] > p[:, 2:]) & (sal > least)
    s = np.where(top, sal, 0)
    o = np.argsort(-s, axis=1)[:, :k]
    power = np.take_along_axis(s, o, 1)
    sp, cp = np.pad(sal, ((0, 0), (4, 4))), np.pad(CENTS, (4, 4))
    i = o[:, :, None] + 4 + np.arange(-4, 5)[None, None]
    w = sp[np.arange(n)[:, None, None], i]
    return (w * cp[i]).sum(2) / np.maximum(w.sum(2), 1e-12), power


def track_pitch(c, power, voiced_at=0.035, per_semitone=0.9, cap=6.0, switch=1.6):
    """Camino de tono mas creible (programacion dinamica) entre los picos de cada trama. Devuelve Hz, 0 = sordo."""
    if len(c) == 0:
        return np.zeros(0)
    n, k = c.shape
    cost = np.where(power > 0, -np.log(np.maximum(power, 1e-6)), 1e3)
    mute = -np.log(voiced_at)
    acc = np.concatenate((cost[0], [mute]))
    back = np.zeros((n, k + 1), np.int16)
    move = np.zeros((k + 1, k + 1))
    move[:k, k] = move[k, :k] = switch
    cols = np.arange(k + 1)
    for t in range(1, n):
        d = np.abs(c[t][None] - c[t - 1][:, None]) / 100
        move[:k, :k] = np.minimum(per_semitone * np.maximum(d - 0.35, 0), cap)
        s = acc[:, None] + move
        j = s.argmin(0)
        back[t] = j
        acc = s[j, cols]
        acc[:k] += cost[t]
        acc[k] += mute
    s = int(acc.argmin())
    path = np.empty(n, int)
    for t in range(n - 1, -1, -1):
        path[t] = s
        s = int(back[t][s])
    cents = c[np.arange(n), np.minimum(path, k - 1)]
    return np.where(path < k, 10 * 2 ** (cents / 1200), 0.0)


def runs(mask):
    d = np.diff(np.concatenate(([0], mask.astype(int), [0])))
    return list(zip(np.flatnonzero(d == 1), np.flatnonzero(d == -1)))


def tidy_pitch(f0, gap=4, island=3, near=3.0):
    """Une huecos de hasta 40 ms entre notas parecidas y quita tonos sueltos de menos de 30 ms."""
    f = f0.copy()
    for a, b in runs(f <= 0):
        if a == 0 or b == len(f) or b - a > gap:
            continue
        lo, hi = np.log2(f[a - 1]), np.log2(f[b])
        if abs(lo - hi) * 12 <= near:
            f[a:b] = 2 ** np.linspace(lo, hi, b - a + 2)[1:-1]
    for a, b in runs(f > 0):
        if b - a < island:
            f[a:b] = 0
    return f


def bridge(f0):
    """El tono sin huecos: en las consonantes sordas y en las pausas, una linea recta de vocal a vocal (y en las puntas, el de la vocal mas
    cercana), en vez de caer a cero de golpe. Lo que no tiene ninguna vocal se queda como esta."""
    v = np.flatnonzero(f0 > 0)
    return np.interp(np.arange(len(f0)), v, f0[v]).astype(f0.dtype) if len(v) else f0


def pitch_range(f0):
    """Registro de una voz: tonos (Hz) por debajo de los que queda el 5 %, el 50 % y el 95 % de lo cantado. None si
    apenas hay voz."""
    v = np.asarray(f0, np.float64)
    v = v[v > 0]
    if len(v) < 50:
        return None
    lo, mid, hi = np.percentile(v, [5, 50, 95])
    return {"low": round(float(lo), 1), "mid": round(float(mid), 1), "high": round(float(hi), 1)}


def best_shift(f0, voice, step=12, most=24):
    """Semitonos que hay que mover la toma para que la voz trabaje en su registro. `step`: 12 = solo octavas (sigue en
    el tono de la cancion), 1 = el semitono mas cercano (voz hablada). `voice`: lo que devuelve pitch_range()."""
    v = np.asarray(f0, np.float64)
    v = v[v > 0]
    if len(v) == 0 or not voice:
        return 0
    s = 12 * np.log2(v)
    lo, mid, hi = (12 * np.log2(float(voice[k])) for k in ("low", "mid", "high"))
    best, best_cost = 0, None
    for k in sorted(range(-most, most + 1, step), key=abs):
        d = s + k
        outside = np.maximum(lo - 2 - d, 0) + np.maximum(d - hi - 3, 0)
        cost = outside.mean() + 0.25 * abs(np.median(d) - mid)
        if best_cost is None or cost < best_cost - 0.25:  # ante la duda, lo que menos cambie la toma
            best, best_cost = k, cost
    return int(best)


# ---- Contenido ----

def soft_protect(f0, protect, ramp=5):
    """Peso del indice en cada trama: 1 en lo sonoro, `protect` en lo sordo, con paso gradual."""
    return _smooth(np.where(f0 > 0, 1.0, protect), ramp)


def smooth_frames(d, n=5):
    """Suaviza en el tiempo una matriz [T, C]."""
    w = _hann(n)
    if len(w) == 1 or len(d) < 2:
        return d
    p = np.pad(d, ((len(w) // 2,) * 2, (0, 0)), mode="edge")
    return signal.fftconvolve(p, w[:, None], mode="valid", axes=0).astype(np.float32)


# Variacion del modelo de una pasada a otra (RVC usa 0.67). Con 0.4 las nueve frases de prueba quedan mas cerca de la voz real.
VARIATION = 0.4


# ---- Tonos fijos del sintetizador ----

WOBBLE = 0.015  # 1,5 % de valor eficaz: un cuarto de semitono
WOBBLE_BAND = (2.0, 12.0)  # Hz
TAPS = 16  # muestras a cada lado al recolocar


def wobble(n, depth=WOBBLE, band=WOBBLE_BAND, seed=7):
    """Ondulacion pequena y conocida del tono, un valor por trama de 10 ms: f0 * (1 + wobble).

    El sintetizador de RVC sube de 100 tramas por segundo a miles de muestras con capas cuya rejilla se nota: suma
    tonos fijos en los multiplos exactos de 100 Hz (mas fuertes en los de 1 kHz) que no siguen a la voz. Es el sonido
    metalico. Como esos tonos no dependen del tono pedido, se sintetiza la voz con el tono ondulado y steady() deshace
    la ondulacion moviendo cada muestra: la voz vuelve a su sitio exacto y los que se quedan bailando son los tonos
    fijos, que se deshacen en un soplo muy flojo. Vale para cualquier modelo, tambien los ya entrenados."""
    if n <= 0 or depth <= 0:
        return np.zeros(max(0, n))
    size = 1 << int(np.ceil(np.log2(n + 512)))  # margen: el ruido filtrado es circular
    spec = np.fft.rfft(np.random.RandomState(seed).standard_normal(size))
    f = np.fft.rfftfreq(size, 0.01)
    spec[(f < band[0]) | (f > band[1])] = 0
    d = np.fft.irfft(spec, size)
    d *= depth / np.sqrt(np.mean(d * d))
    return np.clip(d[:n], -4 * depth, 4 * depth)


def steady(y, d, hop):
    """Deshace en el audio `y` la ondulacion `d` (un valor cada `hop` muestras) con la que se sintetizo.
    Mueve cada muestra como mucho unas milesimas de segundo. Devuelve el mismo numero de muestras."""
    n = len(y)
    if n == 0 or len(d) == 0:
        return y
    speed = np.repeat(np.asarray(d, np.float64), hop)[:n]
    speed = np.pad(speed, (0, n - len(speed)))
    place = np.arange(n) + np.cumsum(speed) - speed  # donde deberia sonar cada muestra
    want = np.interp(np.arange(n), place, np.arange(n))  # de que punto de `y` sale cada muestra final
    base = np.floor(want).astype(np.int64)
    frac = np.clip(want - base, 1e-7, 1 - 1e-7)
    k = np.arange(-TAPS + 1, TAPS + 1)
    sign = np.where(k % 2 == 0, -1.0, 1.0)
    ck, sk = np.cos(np.pi * k / TAPS), np.sin(np.pi * k / TAPS)
    src = np.pad(np.asarray(y, np.float64), (TAPS, TAPS + 1))
    out = np.empty(n, np.float32)
    for a in range(0, n, 1 << 15):  # por bloques: la tabla de coeficientes ocupa 32 veces el audio
        b, fr = base[a : a + (1 << 15)], frac[a : a + (1 << 15), None]
        w = sign * np.sin(np.pi * fr) / (np.pi * (k - fr))  # sinc(k - fr)
        w *= 0.5 * (1 + ck * np.cos(np.pi * fr / TAPS) + sk * np.sin(np.pi * fr / TAPS))  # ventana de Hann
        out[a : a + (1 << 15)] = np.einsum("ij,ij->i", src[b[:, None] + k + TAPS], w)
    return out


# Milisegundos que se corre la fuente del tono en cada pasada. Las copias van de 100 en 100 Hz (10 ms) y las mas fuertes, de 1000 en 1000 (1 ms): con
# estos huecos se anulan unas y otras. Con cuatro pasadas no se acerca mas a la voz real que con tres.
SHIFTS = {1: (0.0,), 2: (0.0, 4.5), 3: (0.0, 10 / 3, -10 / 3)}
COMMON_TOP = 5500.0  # Hz: por encima, casi todo lo que hay entre los armonicos es aire de la voz y brillo, y no se toca


def common(takes, f0, hop, top=COMMON_TOP):
    """Una voz a partir de varias pasadas [pasadas, muestras]: la primera, sin lo que no tienen todas, donde hay voz y por debajo de `top`.

    Las capas que suben la frecuencia no tratan igual todas las muestras de una trama, y eso deja a los lados de cada armonico copias suyas,
    a 100, 200... 1000 Hz: un ruido ronco que sigue a la voz, y por eso steady() no puede con el. Las copias dependen de por donde iba la trama
    y la voz no: si la fuente del tono se corre unos milisegundos y el resultado se devuelve a su sitio, la voz es la misma y las copias cambian.
    Las eses, el aire y el brillo son los de la primera pasada, sin tocar. f0: el de la toma (0 = sordo), una trama cada `hop` muestras."""
    extra = takes[0] - np.mean(takes, axis=0)
    extra = signal.fftconvolve(extra, signal.firwin(127, top, fs=100 * hop), "same")
    v = np.interp(np.arange(len(extra)) / hop, np.arange(len(f0)) + 0.5, _smooth((np.asarray(f0) > 0).astype(float), 5))
    return (takes[0] - extra * v).astype(np.float32)


# ---- Consonantes y respiraciones de verdad ----

def _stft(x, n, hop):
    w = np.hanning(n + 1)[:-1]
    p = np.pad(x, (n, n + hop))
    k = 1 + (len(p) - n) // hop
    return np.fft.rfft(np.lib.stride_tricks.sliding_window_view(p, n)[::hop][:k] * w, axis=1)


def _istft(s, n, hop, length):
    w = np.hanning(n + 1)[:-1]
    y = np.fft.irfft(s, n=n, axis=1) * w
    out, norm = np.zeros(n + hop * len(s)), np.zeros(n + hop * len(s))
    turns = n // hop
    for k in range(turns):  # las ventanas k, k+turns, k+2*turns... no se pisan: se suman de una vez
        part = y[k::turns]
        a = k * hop
        out[a : a + part.size] += part.reshape(-1)
        norm[a : a + part.size] += np.tile(w * w, len(part))
    return (out / np.maximum(norm, 1e-6))[n : n + length]


def _band_smooth(p, sr, n, octave=1 / 3):
    """Suaviza en frecuencia (anchura proporcional, minimo 150 Hz) con sumas acumuladas."""
    k = p.shape[1]
    hz = np.arange(k) * sr / n
    half = np.maximum(hz * (2 ** (octave / 2) - 1), 75.0) / (sr / n)
    a = np.clip(np.floor(np.arange(k) - half), 0, k - 1).astype(int)
    b = np.clip(np.ceil(np.arange(k) + half) + 1, 1, k).astype(int)
    c = np.concatenate((np.zeros((len(p), 1)), np.cumsum(p, 1)), 1)
    return (c[:, b] - c[:, a]) / (b - a)


def real_consonants(y, src, sr, f0, amount, model_sr=None, act=None):
    """y: voz convertida; src: toma original (misma duracion y frecuencia). En lo sordo (f0 = 0, tramas de 10 ms) se
    usa el ruido de la toma con el color de la voz nueva: el ataque de una «t» o el aire de una respiracion son los
    de verdad. Por encima de lo que alcanza el modelo, el aire se trae de la toma con el mismo criterio."""
    if amount <= 0 or len(y) < sr // 10:
        return y
    n = int(round(sr * 0.02)) // 4 * 4
    hop = n // 4
    s_y, s_x = _stft(y, n, hop), _stft(src, n, hop)
    k = min(len(s_y), len(s_x))
    s_y, s_x = s_y[:k], s_x[:k]
    t = (np.arange(k) * hop + n / 2 - n) / sr * 100  # centro de cada ventana en tramas de 10 ms
    grid = np.arange(len(f0))
    unv = np.interp(t, grid, _smooth((f0 <= 0).astype(float), 3))
    unv = np.clip((unv - 0.35) / 0.5, 0, 1)
    if act is not None:
        unv = unv * np.interp(t, np.arange(len(act)), act)
    p_y, p_x = _band_smooth(np.abs(s_y) ** 2, sr, n), _band_smooth(np.abs(s_x) ** 2, sr, n)
    # color: relacion entre las dos en ~80 ms y solo con tramas sordas; los golpes rapidos son los de la toma
    w = np.hanning(18)[1:-1]
    u = unv[:, None] + 1e-3
    num = signal.fftconvolve(np.pad(p_y * u, ((8, 7), (0, 0))), w[:, None], "valid", axes=0)
    den = signal.fftconvolve(np.pad(p_x * u, ((8, 7), (0, 0))), w[:, None], "valid", axes=0)
    gain = np.sqrt(np.clip(num, 0, None) + 1e-14) / np.sqrt(np.clip(den, 0, None) + 1e-14)
    gain = np.clip(gain, 10 ** (-30 / 20), 10 ** (18 / 20))
    hz = np.arange(s_y.shape[1]) * sr / n
    if model_sr and model_sr < sr:
        edge = 0.46 * model_sr
        ref = (hz > 0.36 * model_sr) & (hz < edge)
        gain[:, hz >= edge] = np.minimum(np.median(gain[:, ref], axis=1), 1.0)[:, None]
    a = (amount * unv)[:, None] * np.clip((hz - 300) / 500, 0, 1)[None]  # el cuerpo grave lo pone la voz nueva
    out = s_y * np.sqrt(1 - a) + s_x * gain * np.sqrt(a)
    return _istft(out, n, hop, len(y)).astype(np.float32)


# ---- Dinamica ----

def follow_dynamics(y, sr, x16, slow, fast, act=None):
    """Fuerza de cada frase (`slow`, 0..1, ventana de 0,4 s) y de cada silaba (`fast`, 0..1, 50 ms, hasta 8 dB) como
    en la toma, y silencio donde la toma calla."""
    if len(y) == 0:
        return y
    hop = sr // 100
    m = len(y) // hop + 1
    fit = lambda v: np.interp(np.arange(m), np.arange(len(v)), v)
    a = np.ones(m) if act is None else fit(act)
    on = a > 0.5
    if not on.any():
        return (y * 0).astype(np.float32)
    lx, ly = fit(frame_level(x16, HOP, 6400)), fit(frame_level(y, hop, sr * 2 // 5))
    g = slow * np.clip(lx - ly, -36, 36)
    mean = 10 * np.log10(np.mean(10 ** (lx[on] / 10)) / np.mean(10 ** (ly[on] / 10)))
    g = g + (1 - slow) * mean  # siempre sale al volumen de la toma
    if fast > 0:
        dx, dy = fit(frame_level(x16, HOP, 800)) - lx, fit(frame_level(y, hop, sr // 20)) - ly
        g = g + fast * np.clip(_smooth(dx - dy, 5), -8, 8)
    t = np.arange(m)
    g = np.interp(t, t[on], g[on])
    gain = 10 ** (_smooth(g, 3) / 20) * a
    return (y * np.interp(np.arange(len(y)) / hop, t, gain)).astype(np.float32)


def join(pieces, fade):
    """Une trozos que se pisan `fade` muestras con un fundido de potencia constante."""
    out = pieces[0]
    for p in pieces[1:]:
        k = min(fade, len(out), len(p))
        if k == 0:
            out = np.concatenate((out, p))
            continue
        r = (np.arange(k) + 0.5) / k * np.pi / 2
        mid = out[-k:] * np.cos(r) + p[:k] * np.sin(r)
        out = np.concatenate((out[:-k], mid, p[k:]))
    return out.astype(np.float32)
