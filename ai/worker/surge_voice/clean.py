"""Analisis y limpieza automatica de una grabacion para entrenar una voz (RICJURAM STUDIOS).

analyze(): escucha el archivo por tramos y dice que tiene de verdad: nivel, ruido
de fondo, zumbido de corriente, eco, saturacion y cuanta musica suena debajo.
La musica no se adivina por el espectro: se separan unos pocos trozos cortos con
HTDemucs y se mide lo que NO es voz.

clean_block(): limpia un bloque de alrededor de un minuto. Cada bloque es
independiente (lee un poco de audio de mas a cada lado y luego lo tira), asi que
el trabajo se puede cortar y seguir por el bloque siguiente, y un audio de horas
ocupa en memoria lo mismo que uno de un minuto.

Orden de la limpieza y por que:
 1. Zumbido: es lo unico que se puede restar casi exacto, y confunde a todo lo demas.
 2. Musica: HTDemucs. A la voz separada se le devuelve, solo mientras canta o
    habla, el resto que el modelo no supo a quien dar (mezcla - suma de pistas):
    en las medidas quita un 15-20 % de la distancia mel en la voz sin meter musica en las pausas.
    Con el separador bueno (roformer.py) no queda resto, y de la voz se saca despues solo la principal, sin reverb,
    ecos, dobles ni coros. Entonces el paso 3 sobra.
 3. Eco: prediccion lineal con retardo (WPE; T. Nakatani y otros, 2010). Va antes
    que el ruido porque necesita una senal que solo haya pasado por filtros lineales.
 4. Ruido: ganancia log-MMSE de Ephraim y Malah (1985) con decision dirigida en los
    dos sentidos del tiempo. Solo se baja lo que hace falta para dejar el fondo a
    38 dB de la voz: una toma que ya esta limpia no se toca.
"""
import math

import numpy as np
import scipy.fft as sfft
from scipy import ndimage, signal, special

from .pick import to16k
from .resample import resample
from .wavstream import WavReader

SR_MAX = 48000
ENV = 0.05                 # el nivel se apunta cada 50 ms
BLOCK, SLACK, CONTEXT = 58.0, 5.0, 3.0
PROBE = 5.8                # trozo en el que se busca musica: cabe en un solo tramo de HTDemucs
SILENCE = 1e-6             # -120 dBFS: silencio digital, no es ruido de fondo

TARGET_SNR = 38.0          # con el fondo a 38 dB de la voz ya vale: bajarlo mas se empieza a comer agudos de la voz
MAX_CUT = 20.0             # atenuacion maxima del ruido (dB): mas suena a tunel
MIN_CUT = 3.0              # si hace falta menos que esto, no se toca
SEPARATE_NOISE_SNR = 15.0  # con ruido mas fuerte que esto, separar la voz limpia mejor que reducir el ruido

MUSIC_DB = -38.0           # musica: lo que no es voz queda por encima de esto (dB respecto a la voz)...
MUSIC_TONAL = 0.20         # ... y ademas tiene notas (parte armonica del acompanamiento)
MUSIC_BEAT, BEAT_DB = 0.5, -25.0  # o lleva un pulso: el trap y el reggaeton son casi todo bateria. Medido: ritmos 0,7-0,9; ruidos hasta 0,45
ALONE_DB = -25.0           # en lo que la persona dice que es la voz sola: por debajo de esto son restos de haberla separado
ACCOMP_FLOOR = -48.0       # un bloque con pausas mas calladas que esto no lleva musica debajo
ECHO_DB = -16.5            # parte de la voz que se predice con lo que sono antes: seca -37..-20, sala > -16
ECHO_STRONG_DB = -12.0


class Cancelled(Exception):
    pass


def db(x):
    return 10.0 * math.log10(max(float(x), 1e-20))


def parse_choice(v):
    """auto | si | no (tambien True/False y yes): lo que mandan los botones de la app."""
    if isinstance(v, bool):
        return "yes" if v else "no"
    s = str(v if v is not None else "auto").strip().lower()
    if s in ("", "auto", "automatico", "automático"):
        return "auto"
    if s in ("yes", "si", "sí", "true", "1", "on"):
        return "yes"
    if s in ("no", "false", "0", "off"):
        return "no"
    raise ValueError("Opción no válida: «%s». Usa auto, sí o no." % v)


# ------------------------------------------------------------------ niveles
def envelope(x, sr):
    """Energia media de cada tramo de 50 ms."""
    n = int(len(x) / sr / ENV + 1e-6)
    if n == 0:
        return np.array([float(np.mean(x.astype(np.float64) ** 2)) if len(x) else 0.0])
    # Limites redondeados uno a uno: con 22050 Hz, 50 ms no son muestras enteras y se iria desplazando.
    e = np.round(np.arange(n + 1) * ENV * sr).astype(np.int64)
    c = np.concatenate(([0.0], np.cumsum(x[: e[-1]].astype(np.float64) ** 2)))
    return np.diff(c[e]) / np.diff(e)


def active_power(env):
    """Energia media de los tramos con voz (a menos de 30 dB de los mas altos)."""
    if len(env) == 0:
        return 0.0
    top = np.percentile(env, 98)
    act = env[env > top * 1e-3]
    return float(act.mean()) if len(act) else 0.0


def floor_power(env, q=10):
    """Energia de lo mas callado sin contar el silencio digital (0 si todo lo callado es silencio digital)."""
    live = env[env > SILENCE ** 2]
    if len(live) < max(4, 0.02 * len(env)):
        return 0.0
    # Si hay mucho silencio digital es que las pausas estan cortadas: no hay fondo que medir ahi.
    return float(np.percentile(live, q))


# -------------------------------------------------------------------- STFT
class Frames:
    """STFT con ventana raiz de Hann de 32 ms cada 8 ms; el mismo solape sirve para el ruido y para el eco."""

    def __init__(self, sr):
        n = int(round(0.032 * sr))
        while n % 4 or sfft.next_fast_len(n) != n:
            n += 1
        self.n, self.hop, self.sr, self.fps = n, n // 4, sr, sr / (n // 4)
        self.win = np.sqrt(0.5 - 0.5 * np.cos(2 * np.pi * (np.arange(n) + 0.5) / n)).astype(np.float32)

    def forward(self, x):
        pad = self.n - self.hop
        xp = np.concatenate([np.zeros(pad, np.float32), x.astype(np.float32), np.zeros(pad + self.hop, np.float32)])
        fr = np.lib.stride_tricks.sliding_window_view(xp, self.n)[:: self.hop]
        return sfft.rfft(fr * self.win, axis=1).astype(np.complex64)

    def inverse(self, X, length):
        fr = sfft.irfft(X, self.n, axis=1) * self.win
        out = np.zeros(self.hop * (len(fr) - 1) + self.n, np.float32)
        for j in range(4):
            seg = fr[j::4].reshape(-1)
            out[j * self.hop : j * self.hop + len(seg)] += seg
        pad = self.n - self.hop
        # Con ventana raiz de Hann y solape 4, la suma de cuadrados vale 2 en todas partes.
        return out[pad : pad + length] * 0.5


# ------------------------------------------------------------------- ruido
def noise_power(P, fps):
    """Fondo de cada banda a lo largo del tiempo [tramas, bandas].

    Percentil 10 de cada banda en una ventana de 4 s: en las pausas de la voz y entre silabas siempre se ve el
    fondo. Encima, un seguimiento rapido del nivel para ruidos que suben y bajan (coches, viento)."""
    S = ndimage.uniform_filter1d(P, max(3, int(round(0.08 * fps))), axis=0, mode="nearest")
    S = ndimage.uniform_filter1d(S, 3, axis=1, mode="nearest") + 1e-13
    bias = 1.3
    D = S[::3]  # ya esta suavizado: con una de cada tres tramas basta
    m, step = max(3, int(4.0 * fps / 3)), max(1, int(0.5 * fps / 3))
    idx = np.arange(0, len(D), step)
    N = np.stack([np.percentile(D[max(0, i - m // 2) : i + m // 2 + 1], 10, axis=0) for i in idx])
    # Una nota tenida mas de 4 s llenaria la ventana entera y pareceria ruido: el fondo de una ventana no puede
    # pasar de 9 dB por encima del fondo del bloque.
    N = np.minimum(N, np.percentile(D, 10, axis=0) * 8.0)
    N = ndimage.uniform_filter1d(N, 5, axis=0, mode="nearest") * bias
    pos = np.clip(np.arange(len(S)) / (3.0 * step), 0, len(idx) - 1)
    a = pos.astype(int)
    b = np.minimum(a + 1, len(idx) - 1)
    f = (pos - a)[:, None].astype(np.float32)
    N = (N[a] * (1 - f) + N[b] * f).astype(np.float32)
    # Nivel del fondo trama a trama: donde hay voz la banda sube, asi que se miran solo las bandas mas bajas.
    r = S / N
    hi = min(r.shape[1], 600)
    if hi > 40:
        g = np.stack([np.percentile(r[:, c], 30, axis=1) for c in np.array_split(np.arange(4, hi), 12)], axis=1)
        g = np.sort(g, axis=1)[:, :6].mean(axis=1)
        L = max(3, int(0.5 * fps))
        g = ndimage.uniform_filter1d(ndimage.percentile_filter(g, 30, size=L, mode="nearest"), L, mode="nearest")
        g = np.clip(g / max(np.percentile(g, 40), 1e-9), 10 ** -0.6, 10 ** 0.6)
        N *= g[:, None].astype(np.float32)
    return N


def log_mmse(P, N, floor):
    """Ganancia por trama y banda. La decision dirigida corre hacia delante y hacia atras y se queda la mayor de
    las dos: hacia delante sola se come el principio de cada consonante."""
    gam = np.clip(P / N, 1e-3, 1e3)
    ex = np.maximum(gam - 1.0, 0.0)
    G = np.zeros_like(P)
    for order in (range(len(P)), range(len(P) - 1, -1, -1)):
        prev = np.ones(P.shape[1], P.dtype)
        for t in order:
            xi = np.maximum(0.98 * prev + 0.02 * ex[t], 10 ** -2.5)
            v = xi * gam[t] / (1 + xi)
            g = xi / (1 + xi) * np.exp(0.5 * special.exp1(np.maximum(v, 1e-6)))
            prev = g * g * gam[t]
            np.maximum(G[t], g, out=G[t])
    return np.clip(G, floor, 1.0)


def reduce_noise(x, sr, mode="auto", target=TARGET_SNR):
    """Baja el ruido de fondo lo justo. Devuelve (audio, {"snr_before", "snr_after", "cut_db"})."""
    fr = Frames(sr)
    X = fr.forward(x)
    P = X.real ** 2 + X.imag ** 2
    e = P.sum(axis=1)
    live = e > SILENCE ** 2 * fr.n * fr.n
    info = {"snr_before": None, "snr_after": None, "cut_db": 0.0}
    if mode == "no" or live.sum() < 1.0 * fr.fps:
        return x, info
    Pl = P[live]
    N = noise_power(Pl, fr.fps)
    act = active_power(e[live])
    noise = float(N.sum(axis=1).mean())
    snr = db(act / max(noise, 1e-20))
    info["snr_before"] = info["snr_after"] = round(snr, 1)
    cut = min(MAX_CUT, max(0.0, target - snr))
    if mode == "yes":
        cut = max(cut, 8.0)
    if cut <= MIN_CUT:
        return x, info
    G = np.full(P.shape, 1.0, np.float32)
    G[live] = log_mmse(Pl, N, 10 ** (-cut / 20))
    y = fr.inverse(X * G, len(x))
    info.update(cut_db=round(cut, 1), snr_after=round(snr + cut, 1))
    return y, info


# ----------------------------------------------------------------- zumbido
class HumScan:
    """Busca un zumbido de red (50 o 60 Hz y sus multiplos) que este SIEMPRE: percentil bajo entre ventanas de 4 s,
    para que no lo confunda un bajo, y que siga igual de fuerte en las pausas, para que no lo confunda alguien que
    habla o canta justo a 100 o 120 Hz."""

    def __init__(self, sr, total_seconds):
        self.sr, self.n = sr, int(4 * sr)
        self.every = max(1, int(math.ceil(total_seconds / 4.0 / 300)))  # 300 ventanas como mucho
        self.win = np.hanning(self.n).astype(np.float32)
        self.top = int(1400 * 4)
        self.short = int(0.2 * sr)
        w = np.hanning(self.short)
        t = np.arange(self.short) / sr
        self.tones = np.stack([w * np.exp(-2j * np.pi * f * t) for f in (50, 100, 150, 60, 120, 180)], axis=1).astype(np.complex64) * (2.0 / w.sum())
        self.rows, self.lines, self.loud = [], [], []
        self.count, self.rest = 0, np.zeros(0, np.float32)

    def add(self, x):
        x = np.concatenate([self.rest, x])
        k = len(x) // self.n
        for i in range(k):
            if self.count % self.every == 0:
                seg = x[i * self.n : (i + 1) * self.n]
                if np.mean(seg.astype(np.float64) ** 2) > SILENCE ** 2:
                    p = np.abs(sfft.rfft(seg * self.win)[: self.top]) ** 2 / float(self.win @ self.win) / self.sr * 2
                    self.rows.append(p.astype(np.float32))
                    c = seg[: self.n // self.short * self.short].reshape(-1, self.short)
                    self.lines.append(np.abs(c @ self.tones))
                    self.loud.append(np.mean(c ** 2, axis=1))
            self.count += 1
        self.rest = x[k * self.n :]

    def result(self):
        """None, o {"hz", "harmonics": [...], "power"} (potencia total del zumbido)."""
        if len(self.rows) < 2:
            return None
        rows = np.stack(self.rows)
        hum = find_hum(np.percentile(rows, 20, axis=0), np.percentile(rows, 60, axis=0), 0.25)
        return hum if hum and self._in_pauses(hum) else None

    def _in_pauses(self, hum):
        """Un zumbido suena igual cuando la voz calla; una voz a ese tono, no."""
        lines, loud = np.concatenate(self.lines), np.concatenate(self.loud)
        live = loud > SILENCE ** 2
        if live.sum() < 10:
            return True
        quiet = live & (loud <= np.percentile(loud[live], 15))
        first = 0 if hum["hz"] < 55 else 3
        low = [first + k - 1 for k in hum["harmonics"] if k <= 3]
        c = max(low, key=lambda i: np.median(lines[live, i]))
        return bool(np.median(lines[quiet, c]) > 0.4 * np.median(lines[live, c]))


def find_hum(low, mid, res):
    """low y mid: percentiles 20 y 60 de la densidad de potencia, con 'res' Hz por punto. None si no hay zumbido.

    Una linea es de la red si sobresale de TODAS sus vecinas (una base que se repite deja lineas juntas por todas
    partes), si esta igual de fuerte todo el rato (una nota de bajo entra y sale) y si forma parte de un peine que
    empieza en 50 o 60 Hz."""
    best = None
    for base in (50.0, 60.0):
        for f0 in np.arange(base - 0.2, base + 0.21, 0.05):
            hs, faint, score, power = [], [], 0.0, 0.0
            for k in range(1, 21):
                c = int(round(k * f0 / res))
                if c + 42 >= len(low):
                    break
                i = c - 1 + int(np.argmax(low[c - 1 : c + 2]))
                side = np.concatenate([low[max(0, i - 40) : i - 3], low[i + 4 : i + 41]])
                prom = 10 * math.log10(low[i] / (np.percentile(side, 95) + 1e-20) + 1e-20)
                if prom < 3.0 or low[i] < 0.4 * mid[i]:
                    continue
                faint.append(k)
                power += float(low[i - 2 : i + 3].sum()) * res
                if prom >= 8.0:
                    hs.append(k)
                    score += min(prom, 40.0)
            steady = hs[:1] in ([1], [2]) and (len(hs) >= 3 or score >= 16)
            if steady and (best is None or score > best[0]):
                best = (score, {"hz": round(float(f0), 2), "harmonics": faint, "power": power})
    return best[1] if best else None


def remove_hum(x, sr, hum, reach=2.0):
    """Resta el zumbido: mide la amplitud y la fase de cada multiplo en +-reach segundos y lo quita. Es una muesca de
    fase cero, tan estrecha que la voz no la nota, y con mas peso donde la voz esta callada. La frecuencia se sigue
    a lo largo del bloque, porque la de la red se mueve unas centesimas de hercio."""
    f0 = float(hum["hz"])
    H = int(round(sr / f0))  # un periodo de red por paso: los multiplos no se mezclan entre si
    T = int(math.ceil(len(x) / H))
    if T < 60:
        return x
    xp = np.pad(x.astype(np.float32), (0, T * H - len(x))).reshape(T, H)
    t = np.arange(T) * H / sr

    def demod(f, ks):
        w = 2 * np.pi * f * ks / sr
        E = np.exp(-1j * np.outer(np.arange(H), w)).astype(np.complex64)
        rot = np.exp(-1j * np.outer(np.arange(T) * H, w)).astype(np.complex64)
        return (xp @ E.real + 1j * (xp @ E.imag)) * rot * (2.0 / H), E, rot

    e = np.mean(xp ** 2, axis=1)
    w0 = 1.0 / (e + np.percentile(e, 20) + 1e-12)
    seg = max(50, int(8.0 * f0))

    def turn(z, ks, grid):
        """Cuanto se aparta la frecuencia en cada ventana de 8 s: la fase de cada multiplo gira k veces mas deprisa
        que la del primero. Devuelve (centros de las ventanas, puntuacion [ventanas, grid])."""
        starts = list(range(0, max(1, T - seg // 2), seg // 2))
        sc = np.zeros((len(starts), len(grid)))
        for n, a in enumerate(starts):
            s = slice(a, min(T, a + seg))
            wz = w0[s, None] * z[s]
            for i, d in enumerate(grid):
                sc[n, i] = np.sum(np.abs(np.sum(wz * np.exp(-2j * np.pi * d * np.outer(t[s], ks)), axis=0)) ** 2)
        return np.array([0.5 * (a + min(T, a + seg)) for a in starts]), sc

    ks = np.array(hum["harmonics"], np.float64)
    z, _, _ = demod(f0, ks)
    grid = np.arange(-0.3, 0.3001, 0.004)
    f = f0 + float(grid[int(np.argmax(turn(z, ks, grid)[1].sum(axis=0)))])

    # Con la frecuencia ya exacta se reconocen tambien los multiplos flojos que tapaba la voz: los que mantienen la
    # fase durante segundos.
    ks = np.arange(1, min(30, int(0.45 * sr / f)) + 1, dtype=np.float64)
    z, E, rot = demod(f, ks)
    line, noise = np.zeros(len(ks)), np.zeros(len(ks))
    for a in range(0, T, seg):
        s = slice(a, min(T, a + seg))
        w = w0[s, None]
        m = np.sum(w * z[s], axis=0) / np.sum(w)
        line += np.abs(m) ** 2
        noise += 8.0 * np.sum(w ** 2 * np.abs(z[s] - m) ** 2, axis=0) / np.sum(w) ** 2  # 8: tramas seguidas se parecen
    use = (line > 5.0 * noise) | np.isin(ks, hum["harmonics"])
    ks, z, E, rot = ks[use], z[:, use], E[:, use], rot[:, use]
    grid = np.arange(-0.06, 0.0601, 0.003)
    mid, sc = turn(z, ks, grid)
    drift = np.interp(np.arange(T), mid, ndimage.uniform_filter1d(grid[np.argmax(sc, axis=1)], 3, mode="nearest"))
    spin = np.exp(-2j * np.pi * np.outer(np.cumsum(drift) * H / sr, ks))
    z = z * spin

    L = int(reach * f0) * 2 + 1
    w = np.repeat(w0[:, None], z.shape[1], axis=1)
    for _ in range(2):
        num = ndimage.uniform_filter1d((w * z).real, L, axis=0, mode="nearest") + 1j * ndimage.uniform_filter1d((w * z).imag, L, axis=0, mode="nearest")
        c = num / (ndimage.uniform_filter1d(w, L, axis=0, mode="nearest") + 1e-20)
        d = np.abs(z - c) ** 2
        w = 1.0 / (d + np.percentile(d, 20, axis=0) + 1e-14)  # segunda vuelta: pesa menos donde canta la voz
    c = c * np.conj(spin)
    # La medida es del centro de cada paso; entre centros se interpola en linea recta.
    slope = (np.concatenate([c[1:], c[-1:]]) - np.concatenate([c[:1], c[:-1]])) * 0.5
    ramp = ((np.arange(H, dtype=np.float32) + 0.5) / H - 0.5)[:, None]
    back, Ec = np.conj(rot), np.conj(E)
    a, b = (c * back).astype(np.complex64), (slope * back).astype(np.complex64)
    y = (a.real @ Ec.real.T - a.imag @ Ec.imag.T) + (b.real @ (Ec.real * ramp).T - b.imag @ (Ec.imag * ramp).T)
    return (xp - y).reshape(-1)[: len(x)].astype(np.float32)


# --------------------------------------------------------------------- eco
def reduce_echo(x, sr, taps=24, delay=4, rounds=3, top_hz=10000.0):
    """WPE de un canal. Devuelve (audio, parte quitada en dB respecto a la entrada).

    Cada banda se predice con lo que sono entre 32 y 220 ms antes, y se resta. Lo que se puede predecir de tan
    atras es la cola de la sala, no la voz. En una voz seca lo quitado queda a -20 dB o menos: esa cifra sirve
    ademas para saber si hay eco."""
    fr = Frames(sr)
    X = fr.forward(x).T  # [bandas, tramas]
    F = min(X.shape[0], int(top_hz / sr * fr.n) + 1)
    T = X.shape[1]
    out = X.copy()
    removed = 0.0
    for lo in range(0, F, 32):  # por grupos de bandas: la matriz de todas a la vez ocuparia mas de 1 GB
        Xb = X[lo : min(F, lo + 32)]
        B = len(Xb)
        Y = np.zeros((B, taps, T), np.complex64)
        for k in range(taps):
            Y[:, k, delay + k :] = Xb[:, : T - delay - k]
        E = Xb
        for _ in range(rounds):
            lam = ndimage.uniform_filter1d(E.real ** 2 + E.imag ** 2, 3, axis=1, mode="nearest")
            lam = np.maximum(lam, 1e-6 * lam.max(axis=1, keepdims=True) + 1e-14)
            W = Y / lam[:, None, :]
            R = np.matmul(W, Y.conj().transpose(0, 2, 1))
            p = np.matmul(W, Xb.conj()[:, :, None])
            tr = np.trace(R, axis1=1, axis2=2).real / taps
            G = np.linalg.solve(R + (1e-3 * tr + 1e-20)[:, None, None] * np.eye(taps, dtype=np.complex64), p)
            E = Xb - np.matmul(G.conj().transpose(0, 2, 1), Y)[:, 0, :]
        removed += float(np.sum(np.abs(Xb - E) ** 2))
        out[lo : lo + B] = E
    total = float(np.sum(np.abs(X[:F]) ** 2))
    return fr.inverse(out.T, len(x)), db(removed / max(total, 1e-20))


def echo_level(x, sr):
    """Cuanto eco hay, en dB (vease reduce_echo). Con menos de 3 s de voz no se puede decir."""
    env = envelope(x, sr)
    act = env > active_power(env) * 1e-3
    if act.sum() * ENV < 3.0:
        return None
    return reduce_echo(x, sr, taps=20, rounds=2)[1]


# ------------------------------------------------------------------ musica
def _notes(x, sr):
    """Por trama de 21 ms: (energia, energia que son notas, es decir lineas horizontales del espectro)."""
    n = sfft.next_fast_len(int(round(0.0853 * sr)))
    if len(x) < 3 * n:
        return np.zeros(1), np.zeros(1)
    fr = np.lib.stride_tricks.sliding_window_view(x.astype(np.float32), n)[:: n // 4] * np.hanning(n).astype(np.float32)
    S = np.abs(sfft.rfft(fr, axis=1))[:, int(70 * n / sr) : int(11700 * n / sr)]
    H = ndimage.median_filter(S, size=(21, 1), mode="nearest")
    V = ndimage.median_filter(S, size=(1, 31), mode="nearest")
    e = S ** 2
    return e.sum(axis=1), np.where(H > 2.5 * V, e, 0.0).sum(axis=1)


def tonal_share(x, sr):
    """Parte de la energia que son notas. Musica: 0,2-1; ruido: 0-0,05."""
    e, t = _notes(x, sr)
    return float(t.sum() / (e.sum() + 1e-20))


def beat(x, sr):
    """De 0 a 1, cuanto se repite el patron de golpes. La musica con bateria apenas tiene notas (0,1-0,16) y se tomaba por ruido:
    se le pasaba el reductor y se entrenaba con el ritmo dentro. El trafico, la lluvia, los aplausos o un teclado no llevan
    compas. Se miran las subidas de tres bandas (bombo, caja, platos) cada 10 ms, y si vuelven a caer a la misma distancia."""
    n, best = int(round(0.010 * sr)), 0.0
    if len(x) < 250 * n:
        return 0.0
    for kind, f in (("lowpass", 160.0), ("bandpass", (160.0, 2500.0)), ("highpass", 4000.0)):
        if np.max(f) >= 0.45 * sr:  # un audio de telefono no llega a los platos
            continue
        y = signal.sosfilt(signal.butter(2, f, kind, fs=sr, output="sos"), x.astype(np.float64)) ** 2
        e = y[: len(y) // n * n].reshape(-1, n).mean(axis=1)
        d = np.maximum(np.diff(np.log(e + 1e-3 * e.mean() + 1e-12)), 0.0)
        d = np.convolve(d, np.hanning(5) / 2.0, mode="same")
        d -= d.mean()
        if d.std() < 1e-9:
            continue
        a = signal.fftconvolve(d, d[::-1])[len(d) - 1 :]
        a = a / a[0] * len(d) / np.arange(len(d), 0, -1)
        best = max(best, float(a[20:130].max()))  # de 0,2 a 1,3 s: de semicorchea a dos negras
    return min(1.0, best)


def music_in_pauses(x, sr, limit=MUSIC_DB):
    """Hay musica debajo? Para cuando no se puede separar la voz: se mira solo el 5 % mas callado del trozo (20 s o mas).
    Si ahi sigue sonando algo y son notas, es musica: alguien que canta solo tambien calla para respirar."""
    e, t = _notes(x, sr)
    top = np.percentile(e, 95)
    if top <= 0:
        return False
    quiet = e <= np.percentile(e, 5)
    level = db(e[quiet].mean() / e[e > top * 1e-3].mean())
    return bool(level > limit and t[quiet].sum() >= 0.6 * e[quiet].sum())


# Musica debajo de una voz, sin separarla: para cuando no hay con que, o la persona dice que ya es la voz sola y solo hay que comprobarlo.
# Un instrumental lleva graves por debajo de donde llega una voz, que van y vienen con el bombo y el bajo, y cuando la voz calla sigue sonando
# con notas. La cola de una reverb, un coro o un doble tambien tienen notas, pero no esos graves; un ruido de fondo los lleva, pero fijos.
UNDER = 30.0                # segundos que se miran de una vez
UNDER_SURE = 1.0            # nota desde la que un trozo cuenta por si solo
_LOW = signal.butter(6, (30, 66), "bandpass", fs=1000, output="sos")
_UNDER_W = np.array([0.0888, 0.109, 0.167, 0.111, 2.58])
_UNDER_0 = 5.01


def under_marks(x, sr):
    """Lo que se mira de un trozo, todo en dB respecto a la voz: graves de media, graves de lo normal, cuanto van y vienen, lo callado y, de
    0 a 1, que parte de lo callado son notas. None si es muy corto o no suena nada."""
    x, n, hop = to16k(x, sr), 1024, 256
    m = len(x) // hop
    if m < 250:
        return None
    lo = signal.sosfiltfilt(_LOW, signal.resample_poly(x, 1, 16)) ** 2
    lo = lo[: len(lo) // 16 * 16].reshape(-1, 16).mean(axis=1)  # cada 16 ms, como las tramas
    fr = np.lib.stride_tricks.sliding_window_view(np.pad(x, (n // 2, n // 2)), n)[: m * hop : hop] * np.hanning(n).astype(np.float32)
    S = np.abs(sfft.rfft(fr, axis=1))[:, 5:487] ** 2 / (n * n * 0.1875)
    e = S[:, 1:].sum(axis=1)  # 80-7600 Hz
    top = np.percentile(e, 98)
    if top < 1e-9:
        return None
    act, e = e[e > top * 1e-3].mean(), ndimage.uniform_filter1d(e, 3)
    on = np.flatnonzero(e > act * 1e-5)  # el silencio de los extremos no dice nada; el de en medio, si: con musica no lo habria
    if on[-1] + 1 - on[0] < 250:
        return None
    S, e, lo = S[on[0] : on[-1] + 1, :315], e[on[0] : on[-1] + 1], lo[on[0] : on[-1] + 1] + 1e-6 * act
    slow, quiet = ndimage.uniform_filter1d(lo, 5), np.flatnonzero(e <= np.percentile(e, 10))
    # Una nota es una raya: la misma frecuencia sobresale de sus vecinas durante varias tramas.
    A = np.sqrt(S)
    line = np.median(A[np.clip(quiet[:, None] + np.arange(-4, 5), 0, len(A) - 1)], axis=1) > 2.5 * ndimage.median_filter(A[quiet], size=(1, 17), mode="nearest")
    notes = np.where(line, S[quiet], 0.0).sum(axis=1) / (S[quiet].sum(axis=1) + 1e-20)
    return np.array([db(lo.mean() / act), db(np.median(slow) / act), db(np.percentile(slow, 90) / np.percentile(slow, 30)),
                     max(-30.0, db(np.percentile(e, 5) / act)), np.median(notes)])


def under(x, sr):
    """Nota de un trozo: por encima de 0 parece que suena musica debajo; de UNDER_SURE en adelante, casi seguro. Los pesos salen de comparar voces
    solas (con reverb, dobles, coros, ruidos de casa) con las mismas voces sobre musica y con canciones de verdad, probando siempre con otras."""
    v = under_marks(x, sr)
    return -9.0 if v is None else float(_UNDER_W @ v + _UNDER_0)


def can_dry(separator):
    """El separador bueno sabe ademas dejar solo la voz principal: sin reverb, ecos, dobles ni coros."""
    return separator is not None and hasattr(separator, "dry")


def split_voice(x, sr, separator):
    """x [canales, muestras] -> (voz, acompanamiento, resto) en mono."""
    s = separator.separate(x, sr)
    voc = s["vocals"].mean(axis=0)
    acc = sum(v for k, v in s.items() if k != "vocals").mean(axis=0)
    return voc, acc, x.mean(axis=0) - voc - acc


def music_probe(x, sr, separator):
    """Mide un trozo: {"accomp_db": lo que no es voz respecto a la voz, "tonal": parte con notas, "beat": si lleva pulso, "voice_db"}."""
    voc, acc, _ = split_voice(x, sr, separator)
    ev, ea = envelope(voc, sr), envelope(acc, sr)
    act = active_power(ev)
    return {"accomp_db": round(db(ea.mean() / max(act, 1e-20)), 1), "tonal": round(tonal_share(acc, sr), 3), "beat": round(beat(acc, sr), 3),
            "voice_db": round(db(act), 1), "mix_db": round(db(envelope(x.mean(axis=0), sr).mean()), 1)}, voc


def is_music(p, limit=MUSIC_DB):
    return p["accomp_db"] > limit and (p["tonal"] >= MUSIC_TONAL or (p["accomp_db"] > BEAT_DB and p.get("beat", 0.0) >= MUSIC_BEAT))


def is_only_music(p):
    """Un trozo donde lo que sale como voz es una filtracion: no hay nadie cantando ni hablando."""
    return p["accomp_db"] > 15.0


# ------------------------------------------------------------------ lectura
class Source:
    """Un archivo de audio leido por tramos, ya en mono o estereo y a 48 kHz como mucho."""

    def __init__(self, path):
        self.reader = WavReader(path)
        r = self.reader
        self.sr = r.sr if r.sr <= SR_MAX else (44100 if r.sr % 44100 == 0 else SR_MAX)
        g = math.gcd(r.sr, self.sr)
        self.up, self.down = self.sr // g, r.sr // g
        self.frames = r.frames // self.down * self.up
        self.seconds = r.frames / r.sr
        self.channels = "mean"  # mean | left | right; lo decide analyze()

    def close(self):
        self.reader.close()

    def raw(self, start, count):
        """Muestras originales [canales, n] (como mucho dos canales) desde la posicion 'start' del archivo."""
        x = self.reader.read(start, count).T
        if x.shape[0] > 2:
            x = x[:2]
        if self.channels == "left":
            x = x[:1]
        elif self.channels == "right":
            x = x[1:2]
        return x

    def read(self, start, count):
        """Tramo [canales, n] a self.sr; 'start' en muestras de salida, multiplo de self.up."""
        a = start // self.up * self.down
        n = int(math.ceil(count / self.up)) * self.down
        x = self.raw(a, n)
        return resample(x, self.reader.sr, self.sr, axis=1)[:, :count]

    def grid(self, seconds):
        """Muestra de salida mas cercana a un instante que cae en una muestra entera del archivo."""
        return int(round(seconds * self.sr / self.up)) * self.up


def flat_tops(x, sr):
    """Por cada 50 ms: (pico, si la onda tiene la punta plana). x: [canales, muestras].

    Una onda recortada pasa mucho tiempo arriba; una que solo suena fuerte lo toca un instante. Se nota igual despues
    de un MP3, donde el corte ya no es plano del todo y contar muestras al maximo no sirve. Una vocal casi pura (una
    «u» cantada) tambien pasa tiempo arriba, pero sube y baja en curva y no tiene agudos: por eso se mira ademas
    cuanto dura la punta respecto a la ola que la lleva y cuanta energia hay por encima de 1,5 kHz."""
    n = int(x.shape[1] / sr / ENV + 1e-6)
    h = int(ENV * sr)
    if n == 0:
        return np.zeros(0, np.float32), np.zeros(0, bool)
    at = np.round(np.arange(n) * ENV * sr).astype(np.int64)[:, None] + np.arange(h)[None, :]
    f = x[:, at]  # [canales, n, h]
    f = f[np.argmax(np.abs(f).max(axis=2), axis=0), np.arange(n)]  # el canal mas alto de cada tramo
    m = np.abs(f)
    pk = m.max(axis=1)
    top, wave = m >= 0.94 * pk[:, None], m >= 0.7 * pk[:, None]
    flat = top.mean(axis=1)
    # Olas: rachas por encima de 0,7 del pico. De las que llegan arriba, que parte pasan pegadas a el.
    first = wave.copy()
    first[:, 1:] &= ~wave[:, :-1]
    run = np.cumsum(first.reshape(-1)).reshape(n, h) - 1
    k = int(run[-1, -1]) + 1
    size, up = np.bincount(run[wave], minlength=k), np.bincount(run[top], minlength=k)
    row = np.nonzero(first)[0]
    hit = up > 0
    width = np.bincount(row[hit], up[hit], n) / np.maximum(1.0, np.bincount(row[hit], size[hit], n))
    S = np.abs(sfft.rfft(f * np.hanning(h).astype(np.float32), axis=1)) ** 2
    bright = S[:, int(1500 * h / sr) + 1 :].sum(axis=1) / (S.sum(axis=1) + 1e-20)
    look = (flat >= 0.02) & (bright > 1e-3) & ((width >= 0.40) | ((flat >= 0.03) & (bright > 10 ** -1.8)))
    return pk.astype(np.float32), look


def saturated(peaks, flats):
    """Tramos de 50 ms saturados: cerca del tope del archivo y con la punta plana."""
    if len(peaks) == 0:
        return np.zeros(0, bool)
    top = np.percentile(peaks, 99)
    return flats & (peaks >= 0.86 * top) & (top > 0.05)


# ----------------------------------------------------------------- analisis
def scan(src, progress=lambda v: None, cancelled=lambda: False, listen=False):
    """Primera pasada, sin modelos: niveles, saturacion, zumbido y como estan los canales. listen: y si suena musica debajo en cada medio minuto."""
    r = src.reader
    step = int(UNDER) * r.sr  # 30 s justos: los tramos de 50 ms caen igual que si se leyera el archivo entero
    env, peaks, flats, notes, left, right, cross = [], [], [], [], 0.0, 0.0, 0.0
    hum, spec, n = HumScan(r.sr, src.seconds), None, 2048
    for a in range(0, max(1, r.frames), step):
        if cancelled():
            raise Cancelled()
        x = r.read(a, step).T[:2]
        if x.shape[1] == 0:
            break
        left += float(np.sum(x[0].astype(np.float64) ** 2))
        right += float(np.sum(x[-1].astype(np.float64) ** 2))
        cross += float(np.sum(x[0].astype(np.float64) * x[-1]))
        env.append(np.maximum(envelope(x[0], r.sr), envelope(x[-1], r.sr)))
        pk, fl = flat_tops(x, r.sr)
        peaks.append(pk)
        flats.append(fl)
        mono = x.mean(axis=0) if cross >= 0 else x[0]
        hum.add(mono)
        if listen and (x.shape[1] > step / 3 or not notes):  # un final de unos segundos no se juzga solo
            notes.append(under(mono, r.sr))
        if x.shape[1] >= n:  # espectro medio de lo que suena fuerte, para saber hasta donde llegan los agudos
            fr = np.lib.stride_tricks.sliding_window_view(x[0], n)[:: n * 4] * np.hanning(n).astype(np.float32)
            p2 = np.abs(sfft.rfft(fr, axis=1)) ** 2
            q = p2.sum(axis=1)
            sel = p2[q >= np.percentile(q, 70)].sum(axis=0)
            spec = sel if spec is None else spec + sel
        progress(min(1.0, (a + step) / max(1, r.frames)))
    env = np.concatenate(env) if env else np.zeros(1)
    peaks = np.concatenate(peaks) if peaks else np.zeros(0)
    clip = saturated(peaks, np.concatenate(flats) if flats else np.zeros(0, bool))
    return {"env": env, "peak": float(peaks.max()) if len(peaks) else 0.0, "clip": clip, "hum": hum.result(), "left": left,
            "right": right, "cross": cross, "bandwidth": _bandwidth(spec, r.sr), "under": notes}


def _bandwidth(spec, sr):
    if spec is None:
        return sr / 2.0
    s = 10 * np.log10(ndimage.uniform_filter1d(spec, 9, mode="nearest") + 1e-20)
    f = np.linspace(0, sr / 2, len(s))
    ref = np.max(s[(f > 100) & (f < 4000)]) if (f > 100).any() else np.max(s)
    ok = np.flatnonzero(s > ref - 65)
    return float(f[ok[-1]]) if len(ok) else 0.0


def pick_channels(sc):
    """En estereo: la media, salvo que un lado este muerto o que los dos se anulen al sumarlos."""
    l, r = sc["left"], sc["right"]
    if l <= 0 and r <= 0:
        return "mean"
    if l < r * 10 ** -2.5:
        return "right"
    if r < l * 10 ** -2.5:
        return "left"
    if sc["cross"] / math.sqrt(l * r) < -0.5:
        return "left"
    return "mean"


def probe_spots(env, seconds=PROBE):
    """Donde escuchar si hay musica: la ventana con el fondo mas alto (si ahi no la hay, no la hay en ningun
    sitio) y otras repartidas para saber cuanta. Lista vacia si en todas hay pausas calladas."""
    w = int(round(seconds / ENV))
    act = active_power(env)
    quiet = act * 10 ** (ACCOMP_FLOOR / 10)
    if len(env) <= w:
        return [0.0] if floor_power(env) > quiet else []
    st = np.arange(0, len(env) - w + 1, w)
    fl = np.array([floor_power(env[s : s + w]) for s in st])
    voiced = np.array([(env[s : s + w] > act * 10 ** -2.0).mean() for s in st])
    ok = np.flatnonzero(voiced > 0.25)
    if len(ok) == 0:
        ok = np.arange(len(st))
    order = [ok[np.argmax(fl[ok])]]
    if fl[order[0]] <= quiet:
        return []
    for q in (0.5, 0.17, 0.83, 0.33):  # repartidas por el archivo
        c = ok[np.argmin(np.abs(st[ok] - q * len(env)))]
        if c not in order:
            order.append(c)
    return [float(st[i] * ENV) for i in order]


def loud_spots(notes, strict=True):
    """Que medios minutos llevan musica debajo, por sus notas. strict: lo que se diga aqui se tira, asi que tiene que estar claro en el, en el de
    al lado o en el audio entero; si luego lo confirma el separador basta con que lo parezca."""
    sure = not strict or float(np.mean(notes)) > 0.5 * UNDER_SURE
    return [i for i, v in enumerate(notes) if v > UNDER_SURE or (v > 0 and (sure or max(notes[max(0, i - 1) : i + 2]) > UNDER_SURE))]


def spread_spots(spots, seconds):
    """[[inicio, fin]] en segundos de lo que no se puede usar: esos medios minutos y los de al lado, donde la musica puede empezar o acabar."""
    out = []
    for i in spots:
        a, b = max(0.0, (i - 1) * UNDER), min(seconds, (i + 2) * UNDER)
        if out and a <= out[-1][1]:
            out[-1][1] = b
        else:
            out.append([a, b])
    return out


def analyze(src, separator=None, music="auto", progress=lambda v: None, cancelled=lambda: False, max_probes=3, alone=False):
    """Diagnostico de un archivo. Devuelve un dict que se puede guardar en JSON, salvo "env" (energia cada 50 ms) y
    "clip" (tramos saturados), que son arrays. alone: la persona dice que ya es la voz sola (y entonces music es "no"): se comprueba sin separar
    nada, y el separador solo confirma, si lo hay, lo que suene a musica."""
    listen = alone or (separator is None and music != "no")
    sc = scan(src, lambda v: progress(0.5 * v), cancelled, listen)
    env, r = sc["env"], src.reader
    src.channels = pick_channels(sc)
    act = active_power(env)
    rep = {"seconds": round(src.seconds, 2), "sr": r.sr, "channels": r.channels, "use_channels": src.channels,
           "peak_db": round(20 * math.log10(max(sc["peak"], 1e-6)), 1), "level_db": round(db(act), 1),
           "clip_seconds": round(float(sc["clip"].sum()) * ENV, 2), "bandwidth_hz": int(sc["bandwidth"]), "hum": None, "music": None, "echo_db": None}
    rep["env"], rep["clip"] = env, sc["clip"]
    if act < 10 ** -6.0:  # -60 dBFS
        rep["problem"] = "Este audio está en silencio o grabado demasiado bajo. Prueba con otro."
        progress(1.0)
        return rep
    if sc["hum"]:
        level = db(sc["hum"]["power"] / act)
        if level > -55.0:
            rep["hum"] = {"hz": sc["hum"]["hz"], "harmonics": sc["hum"]["harmonics"], "db": round(level, 1)}

    def piece(t, seconds):
        if not rep["hum"]:
            return src.read(src.grid(t), int(seconds * src.sr))
        # El zumbido se quita mejor con mas audio alrededor: lo que quedase pareceria musica o eco.
        a = max(0.0, t - 10.0)
        i, n = src.grid(t) - src.grid(a), int(seconds * src.sr)
        x = src.read(src.grid(a), i + n + int(10 * src.sr))
        return np.stack([remove_hum(c, src.sr, rep["hum"]) for c in x])[:, i : i + n]

    # Ruido de fondo, ya sin el zumbido, en los tramos con mas pausas.
    probes, voices = [], []
    rep["snr_db"] = _snr(piece, src, env)
    # Lo que rompe una toma muy saturada suena a notas y se separa como musica: ahi se exige que suene mas.
    limit = MUSIC_DB if rep["clip_seconds"] < 0.03 * (env > act * 1e-3).sum() * ENV else -20.0
    loud = loud_spots(sc["under"], separator is None) if sc["under"] else []
    if listen:
        rep["under"] = [round(v, 1) for v in sc["under"]]
    if loud and rep["hum"]:  # el zumbido tambien es grave y sigue en las pausas: se vuelve a mirar sin el
        loud = [i for i in loud if under(piece(i * UNDER, UNDER).mean(axis=0), src.sr) > 0]
    if alone:  # lo que queda de musica al sacar una acapella no cuenta: esta mucho mas abajo
        limit = max(limit, ALONE_DB)
    if separator is not None and (music != "no" or loud):
        if music != "no":
            spots = probe_spots(env)[:max_probes]
        else:  # donde mas canta de los medios minutos en los que mas se nota
            part = lambda i: env[int(i * UNDER / ENV) : int((i + 1) * UNDER / ENV)]
            spots = [i * UNDER + _loudest(part(i), PROBE) for i in sorted(loud, key=lambda i: -sc["under"][i])[:max_probes]]
        for i, t in enumerate(spots):
            if cancelled():
                raise Cancelled()
            p, voc = music_probe(piece(t, PROBE), src.sr, separator)
            p["at"] = round(t, 1)
            probes.append(p)
            voices.append(voc)
            progress(0.5 + 0.4 * (i + 1) / len(spots))
            if i == 0 and music != "no" and not is_music(p, limit) and not is_only_music(p):
                break  # donde mas fondo hay no hay musica: no hace falta mirar mas
    elif separator is None and listen:
        rep["music_left"] = bool(loud)
        rep["music_at"] = spread_spots(loud, src.seconds)
    hits = [p for p in probes if is_music(p, limit) or is_only_music(p)]
    if probes:
        rep["probes"] = probes
        if hits:
            withv = [p["accomp_db"] for p in hits if not is_only_music(p)]
            rep["music"] = {"db": round(float(np.median(withv)), 1) if withv else None, "share": round(len(hits) / len(probes), 2)}
            if len(hits) == len(probes) and not withv and (music != "no" or len(loud) >= 0.8 * len(sc["under"])):
                rep["problem"] = "No se oye ninguna voz: solo música o ruido. Prueba con otro."
        rep["accomp_db"] = probes[0]["accomp_db"]
    # Eco: sobre la voz ya separada si habia musica, o sobre el trozo con mas voz.
    if cancelled():
        raise Cancelled()
    if hits:
        cand = [v for p, v in zip(probes, voices) if not is_only_music(p)]
        rep["echo_db"] = max((e for e in (echo_level(v, src.sr) for v in cand[:2]) if e is not None), default=None)
    else:
        t = _loudest(env, 10.0)
        rep["echo_db"] = echo_level(piece(t, 10.0).mean(axis=0), src.sr)
    if rep["echo_db"] is not None:
        rep["echo_db"] = round(rep["echo_db"], 1)
    progress(1.0)
    return rep


def _loudest(env, seconds):
    """Instante donde empieza el tramo de 'seconds' con mas voz."""
    w = int(seconds / ENV)
    if len(env) <= w:
        return 0.0
    act = (env > active_power(env) * 1e-2).astype(np.float64)
    c = np.convolve(act, np.ones(w), "valid")
    return float(np.argmax(c) * ENV)


def _snr(piece, src, env):
    """Ruido de fondo en el tramo de 20 s con las pausas mas claras."""
    w = int(20.0 / ENV)
    act = active_power(env)
    best, at = None, 0.0
    for s in range(0, max(1, len(env) - w + 1), max(1, w // 2)):
        e = env[s : s + w]
        voiced = (e > act * 1e-2).mean()
        if voiced < 0.25 and len(env) > w:
            continue
        f = floor_power(e)
        if best is None or f < best:
            best, at = f, s * ENV
    x = piece(at, 20.0).mean(axis=0)
    fr = Frames(src.sr)
    X = fr.forward(x)
    P = X.real ** 2 + X.imag ** 2
    e = P.sum(axis=1)
    live = e > SILENCE ** 2 * fr.n * fr.n
    if live.sum() < fr.fps:
        return None
    n = float(noise_power(P[live], fr.fps).sum(axis=1).mean())
    return round(min(90.0, db(active_power(e[live]) / max(n, 1e-20))), 1)


def make_plan(rep, music="auto", noise="auto", echo="auto", separator=True, separate_below=SEPARATE_NOISE_SNR):
    """Que se le va a hacer a esta fuente y por que. Devuelve {"separate","noise","echo","hum"} y las notas en palabras.
    separator: si se puede separar la voz; separate_below: con mas ruido que esto se separa en vez de solo reducir."""
    notes = []
    snr = rep.get("snr_db")
    m = rep.get("music")
    plan = {"separate": "no", "noise": noise, "echo": False, "hum": rep.get("hum")}
    if music == "yes" and separator:
        plan["separate"] = "all"
        notes.append("Se separa la voz de la música, como has pedido.")
    elif m and music == "auto":
        plan["separate"] = "where"
        if m["db"] is None or m["db"] > -10:
            notes.append("Tiene música fuerte: se separa la voz.")
        else:
            notes.append("Tiene música de fondo: se separa la voz.")
    elif music == "yes" and not rep.get("music_left"):
        notes.append("No se puede quitar la música: falta el modelo de separación.")
    elif music in ("auto", "yes") and rep.get("music_left"):  # aunque se haya pedido: con ella dentro la voz saldria con musica
        plan["music_left"] = True
        notes.append("Parece que lleva música y no se puede quitar: falta el modelo de separación. Solo se usan las partes sin música.")
    if rep.get("hum") and noise != "no":
        notes.append("Tiene zumbido de corriente de %d Hz: se quita." % round(rep["hum"]["hz"]))
    elif rep.get("hum"):
        plan["hum"] = None
    if not m and not plan.get("music_left") and snr is not None and snr < TARGET_SNR - MIN_CUT:
        if noise == "no":
            notes.append("Tiene ruido de fondo, pero has pedido no tocarlo.")
        elif snr < separate_below and music != "no" and separator:
            plan["separate"] = "all"
            notes.append("Tiene %sruido: se separa la voz del ruido." % ("mucho " if snr < SEPARATE_NOISE_SNR else ""))
        elif snr < 30:
            notes.append("Tiene ruido de fondo: se reduce.")
        else:
            notes.append("Tiene un poco de ruido de fondo: se reduce lo justo.")
    e = rep.get("echo_db") if not plan.get("music_left") else None  # las notas largas de la musica parecen eco
    has_echo = e is not None and e > ECHO_DB
    if echo == "yes" or (echo == "auto" and has_echo):
        plan["echo"] = True
    if has_echo:
        if echo == "no":
            notes.append("Suena a habitación con eco, pero has pedido no tocarlo.")
        elif e > ECHO_STRONG_DB:
            notes.append("Suena con bastante eco de habitación: se quita una parte, no todo. Si puedes, graba más cerca del micrófono.")
        else:
            notes.append("Suena con algo de eco de habitación: se reduce.")
    elif echo == "yes":
        notes.append("Se reduce el eco, como has pedido (se oye poco).")
    if rep.get("clip_seconds", 0) >= 1.0:
        notes.append("Hay momentos saturados (el volumen se pasó al grabar): esas frases no se usan.")
    if rep.get("bandwidth_hz", 24000) < 6500:
        notes.append("Suena apagado, como por teléfono: la voz saldrá con menos brillo.")
    if rep.get("level_db", -20) < -40:
        notes.append("Está grabado muy bajo: se sube el volumen.")
    if not notes:
        notes.append("Suena limpio: no hace falta tocarlo.")
    return plan, notes


# ----------------------------------------------------------------- limpieza
def plan_blocks(env, seconds):
    """Corta el audio en bloques de alrededor de un minuto por el momento mas callado. [(inicio, fin)] en segundos."""
    cuts, t = [0.0], 0.0
    while seconds - t > BLOCK + SLACK + 5.0:
        a, b = int((t + BLOCK - SLACK) / ENV), int((t + BLOCK + SLACK) / ENV)
        e = ndimage.uniform_filter1d(env[a:b], 5, mode="nearest")
        t = (a + int(np.argmin(e))) * ENV if len(e) else t + BLOCK
        cuts.append(round(t, 3))
    cuts.append(seconds)
    return [(cuts[i], cuts[i + 1]) for i in range(len(cuts) - 1)]


def merge_voice(voc, rest, sr):
    """Devuelve a la voz separada el resto sin dueno, pero solo mientras hay voz (en las pausas seria musica)."""
    h = max(1, int(0.008 * sr))
    n = len(voc) // h
    if n < 8:
        return voc
    e = np.mean(voc[: n * h].reshape(n, h).astype(np.float64) ** 2, axis=1)
    e = ndimage.uniform_filter1d(e, 7, mode="nearest")
    top = np.percentile(e, 95)
    if top <= 0:
        return voc
    g = np.clip((10 * np.log10(e / top + 1e-12) + 35.0) / 15.0, 0.0, 1.0)
    gs = np.interp(np.arange(len(voc)), (np.arange(n) + 0.5) * h, g).astype(np.float32)
    return voc + gs * rest


def _quiet(y, sr):
    """Cuanto mas calladas estan las pausas que la voz, en dB."""
    e = envelope(y, sr)
    return db(active_power(e) / max(floor_power(e), 1e-20))


def clean_block(x, sr, plan, lead=0, count=None, separator=None, separate=True, cancelled=lambda: False):
    """x [canales, muestras], con 'lead' muestras de contexto delante y 'count' utiles.
    Devuelve (voz limpia en mono, informe del bloque, energia de la musica quitada cada 50 ms o None)."""
    from .mend import STEP, hurt, mend

    count = x.shape[1] - lead if count is None else count
    info = {"separated": False, "echo_db": None, "dry": False}
    accomp, noise = None, plan.get("noise", "auto")
    if plan.get("hum"):
        x = np.stack([remove_hum(c, sr, plan["hum"]) for c in x])
    if can_dry(separator) and (separate or plan.get("echo")):  # en estereo hasta el final: lo que esta a los lados es justo lo que sobra
        voc = separator.separate(x, sr)["vocals"] if separate else x
        if separate:
            info["separated"], accomp = True, envelope((x - voc).mean(axis=0)[lead : lead + count], sr)
        if cancelled():
            raise Cancelled()
        song = x.mean(axis=0)
        y, info["dry"] = mend(song, voc.mean(axis=0), separator.dry(voc, sr).mean(axis=0), sr), True
        info["hurt"] = hurt(song, y, sr)[int(round(lead / sr / STEP)) :]
    elif separate and separator is not None:
        voc, acc, rest = split_voice(x, sr, separator)
        accomp = envelope(acc[lead : lead + count], sr)
        y, info["separated"] = merge_voice(voc, rest, sr), True
    else:
        y = x.mean(axis=0)
    if cancelled():
        raise Cancelled()
    if plan.get("echo") and not info["dry"]:
        y, left = reduce_echo(y, sr)
        info["echo_db"] = round(left, 1)
        if cancelled():
            raise Cancelled()
    # Lo que no es voz ya se ha ido con la musica. El reductor tomaba por ruido la cola de cada silaba y se comia la voz: medido, un 15 % mas de error.
    # Si solo se ha quitado la reverb puede quedar ruido de verdad, y eso se ve en las pausas.
    if noise == "auto" and info["dry"] and (separate or _quiet(y, sr) > TARGET_SNR):
        noise = "no"
    y, n = reduce_noise(y, sr, noise)
    info.update(n)
    return y[lead : lead + count].astype(np.float32), info, accomp


def needs_separation(env, level_db, plan):
    """Un bloque de un audio con musica puede no llevarla (solo la intro, por ejemplo): si sus pausas estan
    calladas, separar es perder el tiempo."""
    if plan["separate"] == "all":
        return True
    if plan["separate"] == "no":
        return False
    return db(floor_power(env)) > level_db + ACCOMP_FLOOR


def read_block(src, a, b):
    """Audio del bloque con contexto a los lados. Devuelve (x, muestras de contexto delante, muestras utiles)."""
    i0, i1 = src.grid(a), min(src.frames, src.grid(b))
    c0 = max(0, i0 - src.grid(CONTEXT))
    x = src.read(c0, i1 + src.grid(CONTEXT) - c0)
    return x, i0 - c0, i1 - i0
