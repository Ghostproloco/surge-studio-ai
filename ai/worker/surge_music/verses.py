"""Donde canta la IA cada verso, y si lo canta (RICJURAM STUDIOS).

Mientras toca, unas cabezas de la red miran la palabra que se esta cantando. Con eso, y sabiendo que la letra va siempre hacia delante, sale
cuando empieza y acaba cada verso y cuanto se ve: un verso que nadie mira es un verso que falta. No hace falta reconocer lo que se oye ni
bajar otra red. La idea es la del programa oficial de ACE-Step 1.5 (licencia MIT); las cuentas son propias y solo piden NumPy."""
import numpy as np

STEP = 0.08  # segundos de cada columna


def _path(cost):
    """El camino mas barato de la primera palabra a la ultima sin volver atras: (fila, columna) de cada paso. Por diagonales: una cancion son dos segundos."""
    n, m = cost.shape
    d, move = np.full((n + 1, m + 1), np.inf), np.zeros((n + 1, m + 1), np.int8)
    d[0, 0] = 0
    for s in range(2, n + m + 1):
        i = np.arange(max(1, s - m), min(n, s - 1) + 1)
        k = s - i
        a = np.stack([d[i - 1, k - 1], d[i - 1, k], d[i, k - 1]])
        best = a.argmin(0)
        d[i, k], move[i, k] = cost[i - 1, k - 1] + a[best, np.arange(len(i))], best
    move[0, :], move[:, 0] = 2, 1
    i, k, out = n, m, []
    while i > 0 or k > 0:
        out.append((i - 1, k - 1))
        t = move[i, k]
        i, k = i - (t != 2), k - (t != 1)
    return np.array(out[::-1])


def _softmax(x, axis):
    e = np.exp(x - x.max(axis, keepdims=True))
    return e / e.sum(axis, keepdims=True)


def _clear(w, hard=2.0):
    """Fuera las rayas: palabras que miran todos los trozos y trozos que miran todas las palabras."""
    x = _softmax(w, -1) * _softmax(w, -2)
    x = np.maximum(x - hard * np.quantile(x, 0.5, -1, keepdims=True), 0)
    x = np.maximum(x - hard * np.quantile(x, 0.5, -2, keepdims=True), 0) ** 2
    return ((x - x.mean()) / (x.std() + 1e-9)).mean(0)


def _pieces(ids, tok):
    """Lo que escribe cada ficha. Una tilde puede ir partida en dos: se apunta en la segunda."""
    out, done = [], ""
    for i in range(len(ids)):
        t = tok.decode(ids[:i + 1], skip_special_tokens=False)
        whole = not t.endswith("\ufffd")
        out.append(t[len(done):] if whole else "")
        done = t if whole else done
    return out


def where(heed, ids, tok):
    """heed: (cabezas, fichas, columnas), de Engine._heed. Devuelve los versos en orden: texto, principio y fin en segundos y 'seen', de 0 a 1."""
    parts, inside, lines, now = _pieces(ids, tok), False, [], []
    for i, t in enumerate(parts + ["\n"]):
        inside = inside or "[" in t
        if i < len(ids) and not inside and any(c.isalnum() for c in t):
            now.append(i)
        if "]" in t:
            inside = False
        if "\n" in t and now:
            lines.append(now)
            now = []
    if not lines:
        return []
    way = _path(-_clear(heed.astype(np.float64)))
    plain = heed.mean(0)
    plain = (plain - plain.min()) / (np.ptp(plain) + 1e-12)
    out = []
    for v in lines:
        cols = way[(way[:, 0] >= v[0]) & (way[:, 0] <= v[-1]), 1]
        out.append({"text": tok.decode([ids[i] for i in range(v[0], v[-1] + 1)]).strip(), "from": round(float(cols.min()) * STEP, 2), "to": round(float(cols.max() + 1) * STEP, 2),
                    "seen": round(float(np.mean([plain[i].max() for i in v])), 3)})
    return out
