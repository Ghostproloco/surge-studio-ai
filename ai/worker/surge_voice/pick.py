"""Corta la voz ya limpia en frases, pone nota a cada una y elige con cuales entrenar (RICJURAM STUDIOS).

Todo se decide con medidas de la senal: ruido que habia, musica que sonaba debajo,
saturacion, dos voces a la vez, susurro, grito, duracion. Cada frase lleva una nota
de 0 a 100, una etiqueta (buena, regular o fuera) y el motivo en palabras.

Si en el audio hablan varias personas, group_speakers() junta las frases que suenan
parecido por su timbre medio (coeficientes cepstrales) y su tono. No es una huella
de voz ni sabe quien es nadie: separa bien a dos personas de un mismo video y peor
entre videos distintos, porque cada microfono cambia el timbre. Por eso, cuando
quedan dos grupos con peso, se pregunta en vez de adivinar.
"""
import math

import numpy as np
from scipy import ndimage, signal

from . import voicefeat as vf

GOOD, REGULAR, OUT = "good", "regular", "out"
LABELS = {GOOD: "buena", REGULAR: "regular", OUT: "fuera"}
GOOD_AT, REGULAR_AT = 70, 45

MAX_PHRASE, SPLIT_FROM = 12.0, 5.0  # mas largas se parten por el sitio mas callado
GAP = 0.5                           # una pausa menor no corta la frase (respirar no la corta)
PRE, POST = 0.15, 0.20              # aire a cada lado: ahi estan el ataque de las consonantes y la respiracion
MIN_SECONDS = 1.0                   # el preparador del dataset tira los trozos con menos de 0,6 s de sonido
Q = vf.N_CEPS

HURT_FROM, HURT_BAD, HURT_COST, HURT_MOST = 2.5, 5.5, 10.0, 55.0  # lo que resta cada dB de error que se espera en lo separado (mend.hurt)
SONG_DB = -12.0  # con la musica por encima de esto respecto a la voz es una cancion, y no alguien hablando con musica de fondo
F0_BINS = 25  # histograma de tonos cada 2 semitonos desde 60 Hz, para elegir con variedad


def to16k(x, sr):
    if sr == vf.SR:
        return x.astype(np.float32, copy=False)
    g = math.gcd(sr, vf.SR)
    return signal.resample_poly(x, vf.SR // g, sr // g).astype(np.float32)


# ------------------------------------------------------------------ frases
def cut_phrases(x16):
    """[(inicio, fin)] en segundos de cada frase, por energia con dos umbrales."""
    fr = vf.frames(x16, 320, vf.HOP)
    e = np.mean(fr.astype(np.float64) ** 2, axis=1)
    if len(e) < 20:
        return []
    e = ndimage.uniform_filter1d(e, 3, mode="nearest")
    top = np.percentile(e, 98)
    if top < 1e-7:  # -70 dBFS: no hay nada
        return []
    act = e[e > top * 1e-3].mean()
    live = e[e > 1e-12]
    floor = np.percentile(live, 5) if len(live) > 0.05 * len(e) else 0.0
    on = min(max(act * 10 ** -3.2, floor * 5.0), act * 10 ** -1.5)
    off = min(on * 0.4, max(act * 10 ** -3.7, floor * 2.2))
    strong, weak = e > on, e > off
    lab, n = ndimage.label(weak)
    keep = np.zeros(n + 1, bool)
    keep[np.unique(lab[strong])] = True
    keep[0] = False
    loud = keep[lab]
    d = np.diff(np.concatenate(([0], loud.astype(np.int8), [0])))
    seg = [list(p) for p in zip(np.flatnonzero(d == 1), np.flatnonzero(d == -1))]
    out = []
    for a, b in seg:
        if out and (a - out[-1][1]) * 0.01 < GAP:
            out[-1][1] = b
        else:
            out.append([a, b])
    parts = []
    es = ndimage.uniform_filter1d(e, 12, mode="nearest")
    for a, b in out:
        while (b - a) * 0.01 > MAX_PHRASE:
            lo, hi = a + int(SPLIT_FROM * 100), min(a + int(MAX_PHRASE * 100), b - 100)
            c = lo + int(np.argmin(es[lo:hi]))
            parts.append((a, c))
            a = c
        parts.append((a, b))
    res, total = [], len(x16) / vf.SR
    for i, (a, b) in enumerate(parts):
        s, t = float(a) * 0.01 - PRE, float(b) * 0.01 + POST
        if i and parts[i - 1][1] * 0.01 > s - POST:
            s = max(s, 0.5 * float(parts[i - 1][1] + a) * 0.01)
        if i + 1 < len(parts) and parts[i + 1][0] * 0.01 < t + PRE:
            t = min(t, 0.5 * float(b + parts[i + 1][0]) * 0.01)
        res.append((max(0.0, s), min(total, t)))
    return res


def features(x16):
    """Rasgos por trama de un bloque entero (se calculan una vez y luego se reparten por frases)."""
    f0, strength, energy = vf.pitch_track(x16)
    f2, ratio = vf.second_voice(x16, f0, energy)
    return {"f0": f0, "strength": strength, "energy": energy, "f2": f2, "ratio": ratio, "ceps": vf.cepstra(x16), "bands": vf.band_levels(x16)}


def overlap_score(f0, f2, ratio, energy, floor=0.0):
    """De 0 a 1, cuanto parece que suenan dos voces a la vez en la frase (0,7: puede que si; 0,9: casi seguro).

    Cuentan la parte de la frase con otro tono seguido debajo y la energia que queda al quitar la voz principal con el
    peine. Esa energia es mayor en las voces graves (el periodo es mas largo y cambia mas), asi que se compara con lo
    normal a ese tono: sin eso, a un hombre de voz grave se le tiraba la mitad de las frases.
    floor: energia del ruido de fondo; el peine lo multiplica por 1,5 y no es otra voz, asi que se descuenta.
    Pesos ajustados con mezclas de verdad conocida de 26 personas, probando siempre con la que se dejaba fuera."""
    loud = energy > np.percentile(energy, 95) * 10 ** -2.5
    base = (f0 > 0) & loud
    if base.sum() < 30 or base.sum() < 0.35 * loud.sum():  # un susurro no tiene tono que comparar
        return 0.0
    ratio = np.maximum(ratio - 1.5 * floor / np.maximum(energy, 1e-12), 0.0)
    rel = np.where((f2 > 0) & base, f2 / np.maximum(f0, 1.0), 1.0)
    other = base & (f2 > 0) & (np.abs(np.log2(rel)) > 0.045) & (ratio > 0.05)
    share = 100.0 * vf.smooth_runs(other, 6).sum() / base.sum()
    pitch = min(2.0, math.log2(float(np.median(f0[base])) / 150.0))
    z = 1.94 * math.sqrt(share) + 27.0 * float(np.median(ratio[base])) + 3.41 * pitch - 8.44
    return 1.0 / (1.0 + math.exp(-max(-30.0, min(30.0, z))))


def voice_stats(f0, energy, ceps):
    """Timbre medio, como varia y tono de una frase: lo que se compara para juntar a la misma persona."""
    v = (f0 > 0) & (energy > np.percentile(energy, 95) * 1e-2)
    c = ceps[v]
    n = int(len(c))
    if n < Q + 4:
        return None
    m = c.mean(axis=0)
    C = np.cov(c.T)
    return {"n": n, "m": [round(float(a), 3) for a in m], "c": [round(float(a), 3) for a in C[np.triu_indices(Q)]],
            "f": round(float(np.median(12 * np.log2(f0[v]))), 2)}


def f0_histogram(f0):
    v = f0[f0 > 0]
    b = np.clip((12 * np.log2(v / 60.0) / 2).astype(int), 0, F0_BINS - 1) if len(v) else np.zeros(0, int)
    return np.bincount(b, minlength=F0_BINS)


def measure_phrase(ft, a, b, floor=0.0):
    """Medidas de la frase entre a y b (segundos dentro del bloque)."""
    s = slice(int(a * 100), max(int(a * 100) + 1, int(b * 100)))
    f0, en = ft["f0"][s], ft["energy"][s]
    top = np.percentile(en, 95) if len(en) else 0.0
    act = en > top * 1e-3
    v = f0 > 0
    voiced = float(v.sum()) * 0.01
    p = {"seconds": round(b - a, 2), "voiced": round(voiced, 2), "active": round(float(act.sum()) * 0.01, 2),
         "level_db": round(10 * math.log10(float(en[act].mean()) + 1e-12) if act.any() else -120.0, 1),
         "f0": round(float(np.median(f0[v])), 1) if v.any() else 0.0,
         "strength": round(float(np.median(ft["strength"][s][v])), 3) if v.any() else 0.0,
         "overlap": round(overlap_score(f0, ft["f2"][s], ft["ratio"][s], en, floor), 3)}
    bands = ft["bands"][s][act] if act.any() else ft["bands"][s]
    lin = np.mean(10 ** (bands / 10), axis=0) if len(bands) else np.ones(3)
    # Un susurro no tiene graves: la voz normal lleva la energia por debajo de 1 kHz.
    p["dark_db"] = round(10 * math.log10((lin[0] + 1e-12) / (lin[1] + lin[2] + 1e-12)), 1)
    h = f0_histogram(f0)
    p["hist"] = {str(i): int(n) for i, n in enumerate(h) if n >= 5}
    p["stats"] = voice_stats(f0, en, ft["ceps"][s])
    return p


# -------------------------------------------------------------------- nota
def judge(p):
    """Nota, etiqueta y motivo de una frase a partir de sus medidas. Se llama tambien al final, cuando ya se sabe
    como suele sonar esa persona (para reconocer un grito).

    En una cancion la musica suena tan fuerte como la voz, y la voz lleva reverb, delay y dobles: es lo normal, y quitada la
    musica sirve. Ahi todo eso resta menos (con las cuentas de una entrevista se tiraban dos tercios de la voz de ocho
    canciones corrientes, y la mitad de ellas no daba ni una frase). El orden es el mismo: lo mas limpio va primero."""
    cuts = []  # (puntos que resta, motivo)
    ratio = p["voiced"] / max(p["active"], 0.05)
    if p["active"] < 0.3 or p["level_db"] < -65:
        return 0, OUT, "Casi no hay voz."
    m = p.get("music_db")
    song = bool(p.get("song"))
    h = p.get("hurt")
    wet = (0.5 if h is None else 0.25) if song else 1.0  # lo que pesan el eco y los dobles: el separador bueno ya los ha quitado casi siempre
    if m is not None and m > 12:
        return 0, OUT, "Es música, no voz."
    if p["seconds"] < MIN_SECONDS or p["active"] < 0.6:
        cuts.append((70, "Es demasiado corta."))
    elif p["active"] < 1.2:
        cuts.append((18, "Es muy corta."))
    if ratio < 0.4 and p["active"] >= 0.6:  # hablando o cantando, la parte con tono pasa de 0,7
        if p["dark_db"] < 1.0:
            cuts.append((45, "Es un susurro."))
        elif ratio < 0.25:
            cuts.append((70, "No parece voz."))
    snr = p.get("snr_db")
    if snr is not None:
        c = max(0.0, (28.0 - snr) * 2.0)
        if c > 0:
            cuts.append((min(60.0, c), "Tenía demasiado ruido de fondo." if c > 30 else "Tenía algo de ruido de fondo."))
    c = lost = 0.0
    if h is not None:  # y se sabe, banda a banda, cuanto la tapaba lo que se ha quitado: eso dice donde ha salido mal, y el volumen de la musica no
        c = lost = min(HURT_MOST, max(0.0, h - HURT_FROM) * HURT_COST)
        buried = h > HURT_BAD
    elif m is not None and m > -22:
        c, buried = min(65.0, (m + 22) * (0.8 if song else 1.7)), m > -2
    if c > 0:
        what = ("Suena con eco.", "Suena con mucho eco.") if m is None else ("Había mucho ruido debajo.", "El ruido tapa la voz.") if p.get("noisy") else \
            ("Tenía música debajo.", "La música tapa la voz.")
        cuts.append((c, what[buried]))
    if p.get("clip", 0.0) > 0.05:
        # En una cancion lo recortado es el master, y casi siempre donde pega el bombo.
        cuts.append(((60 if p["clip"] > 0.12 else 35) * (0.4 if song else 1.0), "Está saturada: el volumen se pasó al grabar."))
    e = p.get("echo_db")
    echo = e is not None and e > -16.5
    if echo and p["overlap"] >= 0.7:  # la cola de una sala grande se parece a otra voz: ahi no se puede acusar a nadie
        cuts.append((45 * wet, "Suena con mucho eco."))
    elif echo:
        cuts.append((min(26.0, 8 + (e + 16.5) * 3.2) * wet, "Suena con eco."))
    elif p["overlap"] >= 0.9:
        cuts.append((60 * wet, "Suenan dos voces a la vez."))
    elif p["overlap"] >= 0.7:
        cuts.append((35 * wet, "Puede que suenen dos voces a la vez."))
    if p.get("shout"):
        cuts.append((35, "Es un grito."))
    score = 100.0 - sum(c for c, _ in cuts)
    if score < REGULAR_AT <= score + lost:
        score = REGULAR_AT  # lo que ha estropeado la separacion ordena, pero no tira ninguna: a quien da pocas canciones le hacen falta
    score = int(round(max(0.0, score)))
    label = GOOD if score >= GOOD_AT else (REGULAR if score >= REGULAR_AT else OUT)
    if not cuts:
        return score, label, "Se oye clara."
    why = max(cuts, key=lambda c: c[0])[1]
    return score, label, why


def phrases_of_block(y, sr, start, snr_db=None, music_env=None, clip_env=None, echo_db=None, noisy=False, song=None):
    """Frases de un bloque ya limpio. start: segundo del archivo donde empieza el bloque. music_env: energia de lo que
    se ha separado de la voz cada 50 ms (del bloque); noisy: eso era ruido y no musica; clip_env: que tramos de 50 ms
    estan saturados (del archivo entero); song: es la voz de una cancion (None: se mira por la musica que sonaba debajo)."""
    x = to16k(y, sr)
    cuts = cut_phrases(x)
    if not cuts:
        return []
    ft = features(x)
    live = ft["energy"][ft["energy"] > 1e-12]
    floor = float(np.percentile(live, 5)) if len(live) else 0.0
    out = []
    for a, b in cuts:
        p = measure_phrase(ft, a, b, floor)
        p["start"], p["end"] = round(start + a, 3), round(start + b, 3)
        p["snr_db"] = snr_db
        p["echo_db"] = echo_db
        if music_env is not None:
            seg = music_env[int(a / 0.05) : max(int(a / 0.05) + 1, int(math.ceil(b / 0.05)))]
            if len(seg):
                p["music_db"] = round(10 * math.log10(float(seg.mean()) + 1e-12) - p["level_db"], 1)
                p["noisy"] = noisy
        if clip_env is not None:
            seg = clip_env[int((start + a) / 0.05) : max(int((start + a) / 0.05) + 1, int(math.ceil((start + b) / 0.05)))]
            p["clip"] = round(float((seg > 0).mean()), 3) if len(seg) else 0.0
        out.append(p)
    levels = [p["music_db"] for p in out if "music_db" in p]
    if song is None:
        song = bool(levels) and not noisy and float(np.median(levels)) > SONG_DB
    for p in out:
        p["song"] = song
        p["score"], p["label"], p["why"] = judge(p)
    return out


def mark_hurt(phrases, hurt, start):
    """Apunta en cada frase cuanto se espera que haya estropeado la voz quitarle la musica, y le pone la nota con eso. hurt: mend.hurt del bloque
    que empieza en el segundo 'start' (None: no se ha separado con las redes buenas, y vale lo fuerte que sonaba la musica)."""
    for p in phrases if hurt is not None else ():
        seg = hurt[int((p["start"] - start) / 0.05) : int(math.ceil((p["end"] - start) / 0.05))]
        seg = seg[np.isfinite(seg)]
        if len(seg):
            p["hurt"] = round(float(seg.mean()), 2)
            p["score"], p["label"], p["why"] = judge(p)


def mark_shouts(phrases):
    """Un grito es mucho mas fuerte y agudo de lo normal en esa persona, y ademas ronco (cantar agudo y fuerte no
    lo es: ahi el tono sigue siendo limpio)."""
    ok = [p for p in phrases if p["f0"] > 0 and p["label"] != OUT]
    if len(ok) < 6:
        return
    f, l = np.median([p["f0"] for p in ok]), np.median([p["level_db"] for p in ok])
    for p in phrases:
        if p["f0"] > 1.5 * f and p["level_db"] > l + 7 and p["strength"] < 0.86:
            p["shout"] = True
            p["score"], p["label"], p["why"] = judge(p)


# ---------------------------------------------------------------- personas
class Voice:
    """Varias frases juntas: su timbre y su tono medios, pesados por la cantidad de voz."""

    def __init__(self, n, m, C, tones, members):
        self.n, self.m, self.C, self.tones, self.members = n, m, C, tones, members

    @staticmethod
    def of(stats, member):
        C = np.zeros((Q, Q))
        C[np.triu_indices(Q)] = stats["c"]
        C = C + C.T - np.diag(np.diag(C))
        return Voice(stats["n"], np.array(stats["m"], np.float64), C, [(stats["f"], stats["n"])], [member])

    def join(self, o):
        n = self.n + o.n
        m = (self.n * self.m + o.n * o.m) / n
        a, b = self.m - m, o.m - m
        C = (self.n * (self.C + np.outer(a, a)) + o.n * (o.C + np.outer(b, b))) / n
        return Voice(n, m, C, self.tones + o.tones, self.members + o.members)

    @property
    def tone(self):
        t = sorted(self.tones)
        w = np.cumsum([n for _, n in t])
        return t[int(np.searchsorted(w, w[-1] / 2))][0]


def _stack(vs):
    return np.array([v.n for v in vs], np.float64), np.stack([v.m for v in vs]), np.stack([v.C for v in vs]), np.array([v.tone for v in vs])


def distance_same_mic(a, vs):
    """Distancia entre voces de una misma grabacion, dividida por la que se espera de la misma persona con esa
    cantidad de voz: alrededor de 1 si es la misma, de 4 en adelante si no."""
    n, m, C, f = _stack(vs)
    W = (a.n * a.C + n[:, None, None] * C) / (a.n + n)[:, None, None] + 1e-3 * np.eye(Q)
    d = a.m - m
    maha = np.einsum("ij,ij->i", d, np.linalg.solve(W, d[:, :, None])[:, :, 0])
    return (maha + 0.056 * (a.tone - f) ** 2) / (213.0 * (1.0 / a.n + 1.0 / n) + 0.6)


def distance_other_mic(a, vs):
    """Entre grabaciones distintas el microfono cambia el timbre medio, asi que pesa mas como VARIA el timbre que
    donde esta. Negativo: probablemente la misma persona; positivo: otra."""
    n, m, C, f = _stack(vs)
    I = 1e-3 * np.eye(Q)
    ld = lambda M: np.linalg.slogdet(M + I)[1]
    W = (a.n * a.C + n[:, None, None] * C) / (a.n + n)[:, None, None]
    cov = ld(W) - (a.n * ld(a.C) + n * ld(C)) / (a.n + n)
    d = (a.m - m) / np.sqrt(np.einsum("ijj->ij", W) + 1e-9)
    med = np.sqrt(np.sum(d[:, 3:] ** 2, axis=1))
    return 0.95 * cov + 5.287 * med + 0.649 * np.abs(a.tone - f) - 438.9 * (1.0 / a.n + 1.0 / n) - 9.679


SAME_MIC_LIMIT = 3.0   # dentro de un audio, dos voces mas cercanas que esto se toman por la misma persona...
DOUBT_LIMIT = 2.1      # ...y mas que esto, sin duda. Entre los dos limites no esta claro: se pregunta
OTHER_MIC_LIMIT = -1.2


def agglomerate(vs, dist, limit):
    """Une de dos en dos lo mas parecido hasta que nada baje del limite."""
    vs = list(vs)
    k = len(vs)
    if k < 2:
        return vs
    D = np.full((k, k), np.inf)
    for i in range(k - 1):
        D[i, i + 1 :] = dist(vs[i], vs[i + 1 :])
    D = np.minimum(D, D.T)
    alive = np.ones(k, bool)
    while alive.sum() > 1:
        i, j = divmod(int(np.argmin(D)), k)
        if not D[i, j] <= limit:
            break
        vs[i] = vs[i].join(vs[j])
        alive[j] = False
        D[j, :] = D[:, j] = np.inf
        rest = [q for q in np.flatnonzero(alive) if q != i]
        if rest:
            d = dist(vs[i], [vs[q] for q in rest])
            D[i, rest] = D[rest, i] = d
    return [vs[i] for i in np.flatnonzero(alive)]


def _people(by_src, limit):
    """Reparte las frases en voces: primero dentro de cada bloque, luego de cada audio y al final entre audios."""
    per_src = []
    for src in sorted(by_src):
        blocks = [agglomerate(v, distance_same_mic, limit) for _, v in sorted(by_src[src].items())]
        per_src.append(agglomerate([v for b in blocks for v in b], distance_same_mic, limit))
    if len(per_src) < 2:
        return per_src[0] if per_src else []
    # Los restos sueltos (menos de 3 s de voz) no dicen nada fiable: se cuelgan del grupo mas parecido despues.
    firm = [v for g in per_src for v in g if v.n >= 300] or [v for g in per_src for v in g]
    loose = [v for g in per_src for v in g if v.n < 300 and v not in firm]
    vs = agglomerate(firm, distance_other_mic, OTHER_MIC_LIMIT)
    for v in loose:
        k = int(np.argmin(distance_other_mic(v, vs)))
        vs[k] = Voice(vs[k].n, vs[k].m, vs[k].C, vs[k].tones, vs[k].members + v.members)
    return vs


def _label(phrases, vs):
    """Apunta en cada frase de que voz es (0, 1, 2... de mas a menos voz) y devuelve cuantas voces tienen peso."""
    for p in phrases:
        p.pop("speaker", None)
    for k, v in enumerate(sorted(vs, key=lambda v: -sum(phrases[i]["seconds"] for i in v.members))):
        for i in v.members:
            phrases[i]["speaker"] = k
    # Frases cortas o casi sin tono: van con la voz de las frases de al lado, si las dos coinciden.
    for i, p in enumerate(phrases):
        if "speaker" in p or p["label"] == OUT:
            continue
        near = [q["speaker"] for q in phrases[max(0, i - 2) : i + 3] if q.get("src") == p["src"] and "speaker" in q]
        if near and len(set(near)) == 1:
            p["speaker"] = near[0]
    return len(main_groups(speaker_groups(phrases)))


def group_speakers(phrases):
    """phrases: lista con "src", "block" y "stats". Pone "speaker" (0, 1, 2... de mas a menos voz) en cada frase.

    Devuelve True si no esta claro cuantas personas hay, es decir, si mirando con mas rigor salen mas voces. Entonces
    las deja separadas: preguntar de mas molesta un momento; mezclar a dos personas estropea la voz."""
    by_src = {}
    for i, p in enumerate(phrases):
        if p.get("stats") and p["stats"]["n"] >= 60 and p["label"] != OUT:
            by_src.setdefault(p["src"], {}).setdefault(p.get("block", 0), []).append(Voice.of(p["stats"], i))
    sure, strict = _people(by_src, SAME_MIC_LIMIT), _people(by_src, DOUBT_LIMIT)
    n = _label(phrases, sure)
    if _label(phrases, strict) > n:
        return True
    _label(phrases, sure)
    return False


def speaker_groups(phrases):
    """Resumen de cada grupo: [{"id": "A", "seconds", "good_seconds", "share", "f0", "sources"}]."""
    out = []
    for k in sorted({p["speaker"] for p in phrases if "speaker" in p}):
        ps = [p for p in phrases if p.get("speaker") == k and p["label"] != OUT]
        if not ps:
            continue
        sec = sum(p["seconds"] for p in ps)
        out.append({"id": group_name(k), "speaker": k, "seconds": round(sec, 1), "good_seconds": round(sum(p["seconds"] for p in ps if p["label"] == GOOD), 1),
                    "f0": round(float(np.median([p["f0"] for p in ps if p["f0"] > 0] or [0.0])), 0), "sources": sorted({p["src"] for p in ps})})
    total = sum(g["seconds"] for g in out) or 1.0
    for g in out:
        g["share"] = round(g["seconds"] / total, 3)
    return out


def group_name(k):
    return chr(65 + k) if k < 26 else "A%d" % (k - 25)


def main_groups(groups, min_share=0.08, min_seconds=30.0):
    """Grupos que cuentan. Lo demas (una frase suelta de otra persona) se deja fuera sin molestar."""
    big = [g for g in groups if g["share"] >= min_share or g["seconds"] >= min_seconds]
    return big or groups[:1]


def song_groups(groups, cover=0.9, most=12):
    """En canciones la misma persona se reparte en muchos grupos pequenos que entre todos pesan mas que los grandes: se ensenan los que hagan
    falta para oir casi toda la voz."""
    out, got = [], 0.0
    for g in sorted(groups, key=lambda g: -g["seconds"]):
        if out and (got >= cover or len(out) >= most):
            break
        out.append(g)
        got += g["share"]
    return out


def closest_groups(phrases, known):
    """{grupo: el de 'known' que mas se le parece}, para los que no se han ensenado."""
    vs = {}
    for i, p in enumerate(phrases):
        if "speaker" in p and p.get("stats") and p["stats"]["n"] >= 60 and p["label"] != OUT:
            k, v = p["speaker"], Voice.of(p["stats"], i)
            vs[k] = vs[k].join(v) if k in vs else v
    ref = [k for k in known if k in vs]
    if not ref:
        return {}
    return {k: ref[int(np.argmin(distance_other_mic(v, [vs[r] for r in ref])))] for k, v in vs.items() if k not in known}


def sample_phrases(phrases, speaker, count=3):
    """Las frases que mejor ensenan como suena un grupo: de entre 2 y 8 s, claras y de sitios distintos."""
    ps = [p for p in phrases if p.get("speaker") == speaker and p["label"] != OUT]
    ps.sort(key=lambda p: (-(2.0 <= p["seconds"] <= 8.0), -p["score"], -p["seconds"]))
    out = []
    for spread in (True, False):
        for p in ps:
            if len(out) >= count:
                return out
            far = all(p["src"] != q["src"] or abs(p["start"] - q["start"]) > 20 for q in out)
            if p not in out and (far or not spread):
                out.append(p)
    return out


# ----------------------------------------------------------------- eleccion
def choose(phrases, seconds, min_seconds=0.0):
    """Elige hasta 'seconds' de voz. Primero las buenas; las regulares solo entran si no se llega a min_seconds.

    Manda la nota, que dice lo bien que ha salido; entre las parecidas gana la que aporta algo: una zona del tono que aun falta o una fuente poco usada."""
    pool = [p for p in phrases if p["label"] == GOOD]
    have = sum(p["seconds"] for p in pool)
    if have < min(seconds, min_seconds):
        extra = sorted((p for p in phrases if p["label"] == REGULAR), key=lambda p: (-p["score"], p.get("hurt", 0.0)))
        for p in extra:
            if have >= min(seconds, min_seconds):
                break
            pool.append(p)
            have += p["seconds"]
    if have <= seconds:
        return sorted(pool, key=lambda p: (p["src"], p["start"]))
    n = len(pool)
    dur = np.array([p["seconds"] for p in pool])
    score = np.array([p["score"] for p in pool], np.float64) / 100.0
    srcs = sorted({p["src"] for p in pool})
    src = np.array([srcs.index(p["src"]) for p in pool])
    H = np.zeros((n, F0_BINS))
    for i, p in enumerate(pool):
        for k, v in p.get("hist", {}).items():
            H[i, int(k)] = v * 0.01
    # Cuanto se quiere de cada zona del tono: a medio camino entre lo que hay y repartir por igual.
    avail = H.sum(axis=0)
    share = avail / max(avail.sum(), 1e-9)
    flat = (avail > 1.0) / max(1, (avail > 1.0).sum())
    want = np.minimum((0.5 * share + 0.5 * flat) * seconds * 0.8, avail) + 1e-6
    per_src = np.array([dur[src == k].sum() for k in range(len(srcs))])
    want_src = np.minimum(seconds / len(srcs) * 1.2, per_src) + 1e-6
    got, got_src = np.zeros(F0_BINS), np.zeros(len(srcs))
    left, taken, total = np.ones(n, bool), [], 0.0
    while total < seconds and left.any():
        need = np.clip(1.0 - got / want, 0.0, 1.0)
        need_src = np.clip(1.0 - got_src / want_src, 0.0, 1.0)
        gain = 2.0 * score + 0.6 * (H @ need) / np.maximum(H.sum(axis=1), 0.1) + 0.4 * need_src[src]
        gain[~left] = -np.inf
        i = int(np.argmax(gain))
        left[i] = False
        if total + dur[i] > seconds + 6.0:
            continue
        taken.append(i)
        total += dur[i]
        got += H[i]
        got_src[src[i]] += dur[i]
    return sorted((pool[i] for i in taken), key=lambda p: (p["src"], p["start"]))


# ------------------------------------------------------------------- nivel
LEVEL_DB, PEAK_DB, SILENCE = -20.0, -1.0, 0.55


def level_gain(p, median_db, peak):
    """Ganancia de una frase para que todas suenen igual de fuerte. Una frase floja no se sube mas de 6 dB por
    encima de las demas (seria subir su fondo) y nunca se pasa de -1 dBFS."""
    g = LEVEL_DB - min(max(p["level_db"], median_db - 6.0), median_db + 6.0)
    return min(10 ** (g / 20.0), 10 ** (PEAK_DB / 20.0) / max(peak, 1e-6))


def fade(x, sr, seconds=0.008):
    n = min(len(x) // 2, max(1, int(seconds * sr)))
    r = np.linspace(0.0, 1.0, n, dtype=np.float32)
    x = x.copy()
    x[:n] *= r
    x[-n:] *= r[::-1]
    return x
