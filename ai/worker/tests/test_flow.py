"""Pruebas del ritmo de una persona (python -m unittest desde ai/worker): de sílabas puestas en sitios conocidos del compás, con su temblor, su adelanto y sus
fallos de oído, tienen que salir esos mismos sitios. Sin modelos ni grabaciones."""
import io
import json
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from surge_voice import autovoice, bars, dataset, flow, manner
from surge_voice.wavstream import WavWriter

# Frases de rap y de estribillo, por el paso en el que entra cada sílaba. Con (3, ...) van en tresillos.
RAP = [[-1, 0, 1, 2, 3, 4, 5, 6, 7, 9, 11, 13], [-2, 0, 1, 2, 4, 5, 6, 8, 10, 12], [-3, -2, 0, 2, 3, 4, 6, 7, 8, 11, 12], [0, 1, 3, 4, 6, 7, 8, 9, 12, 13],
       [-1, 0, 2, 3, 4, 5, 6, 8, 9, 10, 12]]
CORO = [[0, 3, 6, 8, 11, 14], [-2, 0, 4, 6, 8, 12], [2, 4, 7, 8, 12, 14, 16]]
TRES = [[0, 1, 2, 3, 4, 5, 6, 8, 9], [-1, 0, 1, 2, 3, 5, 6, 7, 8, 9], [-2, -1, 0, 2, 3, 4, 5, 6, 8]]


def persona(plan, bpm=92.0, num=4, lag=.03, jitter=.02, swing=0.0, seed=0, src=0, spoken=True, every=1, first=2, miss=0.0, more=0.0):
    """Tomas de una persona que dice las frases de `plan` [(pasos por pulso, [pasos])], una cada `every` compases. Devuelve (tomas, rejilla, verdad)."""
    r, beat, takes, real = np.random.default_rng(seed), 60 / bpm, [], []
    for k, (div, at) in enumerate(plan):
        bar = (first + k * every) * num
        x = np.array(at, np.float64)
        t = (bar + (x + (swing * (x % 2) if div == 4 else 0)) / div) * beat + lag + r.normal(0, .008) + r.normal(0, jitter, len(at))
        keep = r.random(len(t)) >= miss
        keep[0] = True
        t = np.sort(np.append(t[keep], r.uniform(t[0], t[-1], int(r.random() < more))))
        end = t[-1] + .16
        zero = t[0] - .3
        n = int((end - zero + .3) * 100)
        on = ((t - zero) * 100).round().astype(int)
        f0, level = np.zeros(n), np.full(n, -90.0)
        hz = 130 * 2 ** (r.integers(-3, 4, len(t)) / 12)
        for i, a in enumerate(on):
            b = on[i + 1] if i + 1 < len(on) else int((end - zero) * 100)
            m = np.arange(b - a)
            f0[a:b] = hz[i] * 2 ** ((m * .35 if spoken else 0 * m) / 12)  # hablando, el tono no para quieto
            level[a:b] = -20.0 + (3.0 if i % 3 == 0 else 0.0)
        syl = [(int(a), int(a) + 3, int(on[i + 1] - 7 if i + 1 < len(on) else (end - zero) * 100)) for i, a in enumerate(on)]  # entre dos vocales, una consonante
        takes.append({"x": None, "f0": f0, "level": level, "syl": syl, "src": src, "at": float(zero)})
        real.append((div, list(at), (end - lag) / beat - bar))
    g = bars.Grid(np.arange(0, (first + len(plan) * every + 4) * num) * beat, num, 0, 1.0)
    return takes, g, real


def plan(r, kinds, count):
    """`count` frases al azar de las dadas, sin que salga la misma dos veces seguidas."""
    out = []
    while len(out) < count:
        div, at = kinds[int(r.integers(len(kinds)))]
        if not out or out[-1][1] is not at:
            out.append((div, at))
    return out


def mide(takes, grid, least=0.0):
    """Lo que saca flow de esas tomas, sin pedir un mínimo de voz."""
    grid = grid if isinstance(grid, dict) else {0: grid}
    with mock.patch.object(flow, "VOICE", least):
        return flow.measure(manner.study(takes), grid)


class Base(unittest.TestCase):
    def cumple(self, f):
        """Todo lo que promete el perfil a quien lo lee."""
        json.dumps(f, allow_nan=False)
        self.assertEqual(f["v"], 1)
        self.assertIn(f["by"], ("music", "voice"))
        self.assertTrue(80 <= f["tempo"] < 160 and f["n"] > 0 and f["songs"] > 0)
        for k in ("tight", "triplet", "early", "late"):
            self.assertTrue(0 <= f.get(k, 0) <= 1, (k, f.get(k)))
        self.assertTrue(8 <= len(f["lines"]) <= 96)
        for say in ("sung", "melodic", "spoken"):
            self.assertLessEqual(sum(x["say"] == say for x in f["lines"]), 48)
        for x in f["lines"]:
            d, num, at = x["grid"], x.get("num", 4), x["at"]
            self.assertIn((x["say"], d, num), [(a, b, c) for a in ("sung", "melodic", "spoken") for b in (3, 4) for c in (3, 4)])
            self.assertTrue(80 <= x["bpm"] < 160)
            self.assertTrue(3 <= len(at) <= 18 and all(type(v) is int for v in at + x["on"] + [x["end"]]) and all(a < b for a, b in zip(at, at[1:])), at)
            self.assertLessEqual(at[-1] - at[0], 4 * num * d)
            self.assertTrue(-1.5 * d <= at[0] <= 2.5 * d if x["one"] else 0 <= at[0] < d, (at[0], x["one"]))
            self.assertTrue(x["on"] and x["on"] == sorted(set(x["on"])) and 0 <= x["on"][0] and x["on"][-1] < len(at))
            self.assertGreater(x["end"], at[-1])
            if "bars" in x:
                self.assertTrue(x["one"] and 0 < x["bars"] <= 4 and 2 * x["bars"] == int(2 * x["bars"]))
        return f


class Pasos(Base):
    def test_rap_en_semicorcheas(self):
        """Doce compases por minuto de rap, 30 ms por detrás del pulso y con 20 ms de temblor: cada sílaba en su paso."""
        r = np.random.default_rng(1)
        t, g, real = persona(plan(r, [(4, x) for x in RAP], 40))
        with mock.patch.object(flow, "_again", return_value=False):  # aquí las palabras no se saben: que no quite las que suenan igual
            f = self.cumple(mide(t, g))
        self.assertEqual((f["by"], f["songs"], f["tempo"], f["triplet"], len(f["lines"])), ("music", 1, 92.0, 0.0, 40))
        good = [x["at"] == at for x, (_d, at, _e) in zip(f["lines"], real)]
        self.assertGreater(np.mean(good), .9)
        self.assertTrue(all(x["one"] and x["say"] == "spoken" for x in f["lines"]))
        self.assertLessEqual(max(abs(x["end"] - e * 4) for x, (_d, _at, e) in zip(f["lines"], real)), 1.0)
        self.assertEqual({x["bars"] for x in f["lines"][:-1]}, {1})
        self.assertNotIn("bars", f["lines"][-1])
        early = np.mean([at[0] < 0 for _d, at, _e in real])
        self.assertAlmostEqual(f["early"], early, delta=.05)
        self.assertGreater(f["tight"], .6)


    def test_tresillos(self):
        """Una de cada tres frases en tresillos: se reconocen casi todas. Y en quien no los usa, ninguna."""
        r = np.random.default_rng(2)
        t, g, real = persona(plan(r, [(4, x) for x in RAP[:4]] + [(3, x) for x in TRES[:2]], 60), seed=3)
        with mock.patch.object(flow, "_again", return_value=False):
            f = self.cumple(mide(t, g))
        lines = flow._lines(manner.study(t), 0, g)
        said, true = np.array([q["grid"] == 3 for q in lines]), np.array([d == 3 for d, _at, _e in real])
        self.assertGreater((said == true).mean(), .96)
        self.assertGreater(np.mean([q["at"].tolist() == at for q, (_d, at, _e) in zip(lines, real)]), .85)
        self.assertAlmostEqual(f["triplet"], true.mean(), delta=.06)
        t, g, _real = persona(plan(r, [(4, x) for x in RAP + CORO], 60), seed=4, jitter=.028)
        self.assertLessEqual(mide(t, g)["triplet"], .02)

    def test_pocas_silabas_no_son_tresillos(self):
        """Tres sílabas en el pulso caben igual en las dos rejillas: se cuentan en semicorcheas."""
        t, g, _real = persona([(4, [0, 4, 8]), (4, [0, 4, 8, 12])] * 12, seed=5, spoken=False)
        self.assertEqual({q["grid"] for q in flow._lines(manner.study(t), 0, g)}, {4})

    def test_balanceo(self):
        """Con las semicorcheas impares un tercio más tarde, como en mucho rap, siguen siendo semicorcheas y caen en su paso."""
        r = np.random.default_rng(6)
        t, g, real = persona(plan(r, [(4, x) for x in RAP], 40), swing=.3, seed=6)
        lines = flow._lines(manner.study(t), 0, g)
        self.assertEqual({q["grid"] for q in lines}, {4})
        self.assertGreater(np.mean([q["at"].tolist() == at for q, (_d, at, _e) in zip(lines, real)]), .85)

    def test_el_adelanto_no_cuenta(self):
        """Quien va siempre 45 ms por delante del pulso, o por detrás, tiene el mismo ritmo: eso se copia por otro lado."""
        r = np.random.default_rng(7)
        p = plan(r, [(4, x) for x in RAP], 30)
        a, b = (flow._lines(manner.study(persona(p, lag=lag, seed=8)[0]), 0, persona(p, seed=8)[1]) for lag in (-.045, .045))
        self.assertEqual([q["at"].tolist() for q in a], [q["at"].tolist() for q in b])

    def test_todo_a_corcheas(self):
        """A 145, con 32 ms de temblor, una semicorchea dura 103 ms y se fallaría una de cada nueve. Pero si en la canción todo va a corcheas, se aprende de ella."""
        r = np.random.default_rng(9)
        slow = [(4, [2 * v for v in x]) for x in ([0, 1, 2, 4, 5, 6, 8, 10], [-1, 0, 2, 3, 4, 6, 7, 8], [1, 2, 3, 5, 6, 8, 9, 10])]
        t, g, real = persona(plan(r, slow, 40), bpm=145, every=2, jitter=.032, seed=9)
        lines = flow._lines(manner.study(t), 0, g)
        self.assertGreater(np.mean([v == w for q, (_d, at, _e) in zip(lines, real) for v, w in zip(q["at"].tolist(), at)]), .97)
        # A ese tempo, ir 60 ms por detrás parece ir 43 por delante y todo una semicorchea más tarde.
        t, g, real = persona([(4, [2 * v for v in (0, 1, 2, 4, 5, 6, 8, 10)])] * 20, bpm=145, every=2, lag=.06, seed=35)
        self.assertGreater(np.mean([q["at"].tolist() == at for q, (_d, at, _e) in zip(flow._lines(manner.study(t), 0, g), real)]), .85)

    def test_sin_saber_el_uno(self):
        t, g, _real = persona(plan(np.random.default_rng(10), [(4, x) for x in RAP], 40), seed=10)
        g.one = None
        f = self.cumple(mide(t, g))
        self.assertTrue(all(not x["one"] and "bars" not in x for x in f["lines"]))
        self.assertFalse({"early", "late"} & set(f))

    def test_tres_por_cuatro(self):
        waltz = [(4, [0, 2, 4, 6, 8, 10]), (4, [-2, 0, 3, 4, 6, 8]), (4, [4, 5, 6, 8, 10])]
        t, g, _real = persona(plan(np.random.default_rng(11), waltz, 40), num=3, bpm=120, spoken=False, seed=11)
        f = self.cumple(mide(t, g))
        self.assertEqual({x["num"] for x in f["lines"]}, {3})

    def test_de_un_tiron(self):
        """Ocho compases sin respirar: se parten en frases que caben, y casi siempre donde empieza un compás."""
        r = np.random.default_rng(12)
        at = sorted(set(range(-1, 127)) - set(r.integers(0, 127, 30).tolist()))
        t, g, _real = persona([(4, at)] * 3, every=9, seed=12)
        lines = flow._lines(manner.study(t), 0, g)
        self.assertEqual(sum(len(q["at"]) for q in lines), 3 * len(at))
        self.assertTrue(all(3 <= len(q["at"]) <= 18 for q in lines))
        self.assertGreater(np.mean([-5 <= q["at"][0] <= 3 for q in lines]), .8)


class Muestra(Base):
    def test_lo_dudoso_se_deja(self):
        """Dos sílabas en el mismo paso, o una frase que no cae en ningún sitio, no valen de muestra."""
        r = np.random.default_rng(13)
        p = plan(r, [(4, x) for x in RAP], 30)
        t, g, _real = persona(p, seed=13)
        bad = persona([(4, [0, 2, 2.35, 4, 6, 8])] * 40, seed=14)[0][32:36] + persona([(4, [.5, 1.6, 3.4, 4.5, 6.6, 7.5])] * 40, seed=15)[0][37:]
        with mock.patch.object(flow, "_again", return_value=False):
            f = self.cumple(mide(t + bad, bars.Grid(np.arange(0, 200) * 60 / 92, 4, 0, 1.0)))
        self.assertLessEqual(len(f["lines"]), 30)

    def test_el_estribillo_no_llena_la_muestra(self):
        """El mismo estribillo ocho veces, con sus mismas notas, cuenta una. Los versos, todos."""
        r = np.random.default_rng(16)
        verso, g, _real = persona(plan(r, [(4, x) for x in RAP], 40), seed=16)
        coro = []
        for k in range(8):
            for q in persona([(4, x) for x in CORO], first=50 + 4 * k, seed=17, spoken=False)[0]:
                coro.append(q)
        f = self.cumple(mide(verso + coro, bars.Grid(np.arange(0, 400) * 60 / 92, 4, 0, 1.0)))
        self.assertLessEqual(sum(x["say"] != "spoken" for x in f["lines"]), 4)
        self.assertGreater(sum(x["say"] == "spoken" for x in f["lines"]), 20)

    def test_repartida(self):
        """Una canción larga y cuatro cortas, cantadas y rapeadas: hay de todas, y no más de las que caben."""
        r, takes, gs = np.random.default_rng(18), [], {}
        for src, (n, bpm) in enumerate(((90, 92.0), (12, 100.0), (12, 140.0), (12, 88.0), (12, 95.0))):
            for spoken in (True, False):
                t, g, _real = persona(plan(r, [(4, x) for x in (RAP if spoken else CORO)], n), bpm=bpm, seed=20 + src, src=src, spoken=spoken, first=2 if spoken else 100)
                takes, gs[src] = takes + t, bars.Grid(np.arange(0, 900) * 60 / bpm, 4, 0, 1.0)
        with mock.patch.object(flow, "_again", return_value=False):
            f = self.cumple(mide(takes, gs))
        self.assertEqual((len(f["lines"]), f["songs"]), (96, 5))
        for bpm in (92.0, 100.0, 140.0, 88.0, 95.0):
            self.assertGreaterEqual(sum(x["bpm"] == bpm for x in f["lines"]), 14)
        self.assertAlmostEqual(f["tempo"], 92, delta=3)

    def test_poco_o_sin_compas(self):
        """Con poca voz, con pocas frases o con quien no va con la música, no se dice nada."""
        r = np.random.default_rng(19)
        p = plan(r, [(4, x) for x in RAP], 40)
        t, g, _real = persona(p, seed=19)
        self.assertIsNone(mide(t, g, least=flow.VOICE))
        self.assertIsNone(mide(t[:5], g))
        self.assertIsNone(mide([], g))
        self.assertIsNone(mide(t, {}))
        loose = [dict(q, at=q["at"] + float(r.uniform(0, .7))) for q in persona(p, seed=19, jitter=.09)[0]]
        self.assertIsNone(mide(loose, g))

    def test_donde_se_apoya(self):
        """La más fuerte, la más larga y la más aguda de su sitio; y si son todas iguales, al menos una."""
        n = 200
        level, midi = np.full(n, -20.0), np.full(n, 60.0)
        level[60:80], midi[140:160] = -14.0, 65.0
        t, plain = types.SimpleNamespace(soft=level, flat=midi), types.SimpleNamespace(soft=np.full(n, -20.0), flat=np.full(n, np.nan))
        syl = [(a, a + 5, a + 18) for a in range(0, 200, 20)]
        self.assertEqual(flow._leans(flow._stand_out(t, syl, np.ones(10))), [3, 7])
        room = np.ones(10)
        room[5] = 4
        self.assertEqual(flow._leans(flow._stand_out(plain, syl, room)), [5])
        self.assertEqual(len(flow._leans(flow._stand_out(plain, syl, np.ones(10)))), 1)
        self.assertEqual(flow._leans(flow._stand_out(plain, syl[:1], np.ones(1))), [0])

    def test_una_vocal_partida_es_una_silaba(self):
        """En una nota larga la boca se mueve y la vocal parece otra: no es una sílaba nueva. Dos vocales seguidas de verdad («mi amor»), sí."""
        t = types.SimpleNamespace(soft=np.full(300, -20.0))
        said = lambda *syl: [s[0] for s in flow._said(t, {"syl": list(syl)})]
        self.assertEqual(said((0, 5, 40), (40, 50, 90), (100, 105, 120)), [0, 100])  # larga y pegada
        self.assertEqual(said((0, 5, 12), (14, 20, 40), (50, 60, 70)), [0, 50])      # un instante sin vocal en medio
        self.assertEqual(said((0, 5, 14), (14, 20, 30), (36, 40, 50)), [0, 14, 36])  # cortas: «mi-a»
        t.soft[12:16] = -30
        self.assertEqual(said((0, 5, 12), (14, 20, 40)), [0, 14])                    # la voz baja: ahí hay una consonante


class Perfil(Base):
    def test_en_el_perfil(self):
        """Entra en el perfil de canto cuando se sabe de qué segundo es cada frase, con la voz sola también, y no cambia nada de lo demás."""
        takes, _g, _real = persona(plan(np.random.default_rng(30), [(4, x) for x in RAP], 60), seed=30)
        alone, full = manner.measure(takes), manner.measure(takes, heard={0: {"bpm": None}})
        flow_ = self.cumple(full.pop("flow"))
        self.assertEqual((full, flow_["by"]), (alone, "voice"))
        self.assertAlmostEqual(flow_["tempo"], 92, delta=.5)
        self.assertTrue(all(not x["one"] for x in flow_["lines"]))
        self.assertNotIn("flow", manner.measure(takes, heard={}))
        self.assertNotIn("flow", manner.measure(takes, heard={5: {}}))  # de esa canción no hay ninguna frase
        for broken in (mock.patch.object(bars, "grid_by_voice", side_effect=ValueError()), mock.patch.object(flow, "_lines", side_effect=RuntimeError())):
            with broken, mock.patch.object(sys, "stderr", io.StringIO()):
                self.assertEqual({k: v for k, v in manner.measure(takes, heard={0: {"env": np.zeros(3)}}).items() if k != "flow"}, alone)

    def test_con_la_musica_o_con_la_voz(self):
        """Manda la música, si las sílabas caen en lo que se ha contado en ella. Si no la hay, o está mal contada, la voz."""
        takes, g, _real = persona(plan(np.random.default_rng(34), [(4, x) for x in RAP], 30), seed=34)
        ts, alone = manner.study(takes), bars.Grid(g.beats, 4, None, 0, "voice")
        with mock.patch.object(bars, "grid_by_voice", return_value=alone) as voice:
            with mock.patch.object(bars, "grid", return_value=g):
                self.assertIs(flow.grids(ts, {0: {"env": np.zeros(9)}})[0], g)
                voice.assert_not_called()
            for wrong in (None, bars.Grid(np.arange(0, 400) * 60 / 131.7, 4, 0, 1.0)):
                with mock.patch.object(bars, "grid", return_value=wrong):
                    got = flow.grids(ts, {0: {"env": np.zeros(9), "bpm": 92.0}})[0]
                    self.assertEqual(got.by, "voice")
                    self.assertLess(np.abs(got.step(g.beats[4:120], 4) % 4 - 4 * np.round(got.step(g.beats[4:120], 4) % 4 / 4)).max(), .4)
            on, tone, hint = voice.call_args[0]  # cuándo entra cada sílaba, su altura y lo que dice el nombre del archivo
            self.assertEqual((len(on), hint, bool((np.diff(on) >= 0).all())), (len(tone), 92.0, True))
            self.assertTrue(40 < np.nanmin(tone) and np.nanmax(tone) < 60)
            voice.return_value = None
            self.assertEqual(flow.grids(ts, {0: {}, 3: {}}), {})

    def test_un_puente_callado_no_corre_el_pulso(self):
        """Con la voz sola, donde casi no se canta no se oye por dónde va el pulso: lo de antes y lo de después tienen que quedar en la misma rejilla."""
        r, takes = np.random.default_rng(2), []
        for count, first, every, jitter in ((26, 2, 1, .03), (3, 32, 4, .06), (26, 44, 1, .03)):
            takes += persona(plan(r, [(4, x) for x in RAP + CORO], count), first=first, every=every, jitter=jitter, lag=.02, seed=200 + len(takes) // 26 + (count == 3))[0]
        ts, beat = manner.study(takes), 60 / 92
        on = np.sort(np.concatenate([flow._starts(t, flow._said(t, p)) for t in ts for p in t.phrases]))

        def moved(g):
            """Parte de las sílabas que caen en otro sitio que las demás."""
            off = on / beat * 4 - g.step(on, 4)
            return 1 - max(np.mean(np.abs((off - v + 2) % 4 - 2) < .5) for v in np.arange(0, 4, .1))

        self.assertLess(moved(flow.grids(ts, {0: {}})[0]), .02)
        n = np.arange(200)
        slips = bars.Grid((n - np.clip((n - 80) / 40, 0, 1) / 4) * beat, 4, None, 0, "voice", .7)  # una rejilla que resbala una semicorchea a mitad de camino
        self.assertGreater(moved(slips), .3)
        steady = flow._steady(slips, on)
        self.assertLess(moved(steady), .02)
        self.assertEqual((steady.by, steady.one, steady.firm, round(steady.bpm)), ("voice", None, .7, 92))
        faster = lambda t: t - .00012 * t ** 2  # quien de verdad va cada vez más deprisa se queda con la suya
        real = bars.Grid(faster(n * beat), 4, None, 0, "voice")
        self.assertIs(flow._steady(real, faster(on)), real)

    def test_en_palabras(self):
        line = {"say": "spoken", "bpm": 92.0, "grid": 4, "one": True, "at": [-1, 0, 1, 2, 3, 4, 5, 6], "on": [1], "end": 8}
        f = {"v": 1, "triplet": 0.0, "early": .8, "late": .1, "lines": [line] * 10}
        self.assertEqual(flow.words(f), ["Casi siempre empieza la frase un poco antes del golpe fuerte.", "Rapea seguido, casi sin huecos."])
        self.assertEqual(flow.words(dict(f, triplet=.34, early=.2)), ["Mete tresillos en una de cada tres frases.", "Rapea seguido, casi sin huecos."])
        self.assertEqual(flow.words(dict(f, triplet=.7, early=.1, late=.7)), ["Va casi siempre en tresillos.", "Casi siempre deja pasar el golpe fuerte y entra después."])
        self.assertEqual(flow.words(dict(f, early=.4, lines=[dict(line, say="sung", at=[2, 6, 10, 14])] * 10)), [])
        self.assertEqual(flow.words(dict(f, early=.1, lines=[dict(line, at=[0, 1, 3, 5, 6, 8, 9, 11])] * 10)),
                         ["Casi siempre entra justo en el golpe fuerte.", "Rapea seguido, casi sin huecos."])
        for x in np.arange(.14, .6, .01):
            self.assertRegex(flow.words(dict(f, triplet=float(x)))[0], "^Mete tresillos en una de cada (dos|tres|cuatro|cinco|seis|siete) frases.$")
        rap = {"format": 1, "seconds": 90, "kind": {"spoken": 1.0}, "pace": {"spoken": {"rate": 6.4, "slow": 5, "fast": 7, "n": 400}}}
        self.assertEqual(manner.told(dict(rap, flow=f))["words"][:1] + manner.told(dict(rap, flow=f))["words"][-2:], manner.told(rap)["words"][:1] + flow.words(f))

    def test_con_basura_dentro(self):
        """La voz puede venir de otra persona: un ritmo estropeado no quita lo demás ni para nada."""
        good = manner.measure(persona(plan(np.random.default_rng(31), [(4, x) for x in RAP], 20), seed=31)[0])
        plain = manner.aplicar(good)
        for bad in (None, 3, "x", [], {}, {"lines": 4}, {"lines": [1, 2]}, {"lines": [{}] * 12, "triplet": "a"}, {"lines": [{"say": 4, "at": []}] * 12, "triplet": 0},
                    {"lines": [{"at": [1]}] * 9, "triplet": float("nan")}, {"lines": [{"say": "spoken", "at": ["a", None, 3]}] * 9, "triplet": .3},
                    {"lines": [None] * 9, "triplet": 1e9}, {"lines": {"a": 1}, "triplet": -4}):
            self.assertEqual(manner.aplicar(dict(good, flow=bad)), plain)
            self.assertIsInstance(manner.told(dict(good, flow=bad))["words"], list)


class Entrenamiento(unittest.TestCase):
    """Lo que deja el entrenamiento en su carpeta para que se pueda saber el ritmo, y cómo se rehace en las voces de antes."""

    SR = 24000

    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = os.path.join(t.name, "Mi voz")
        self.me = types.SimpleNamespace(stop=types.SimpleNamespace(check=lambda: None), tell=lambda *a, **k: self.said.append(a),
                                        sub=lambda *p: os.path.join(self.d, "auto", *p), _mark=autovoice.AutoVoice._mark,
                                        tools=types.SimpleNamespace(log=lambda text: self.said.append(text)))
        self.said = []
        for x in ("limpias", "elegidas", "frases", "niveles"):
            os.makedirs(self.me.sub(x))

    def entrena(self):
        """Tres canciones de frases inventadas, guardadas por bloques, elegidas a saltos y juntadas con el código del programa. Devuelve el informe del dataset."""
        r, take = np.random.default_rng(32), autovoice.AutoVoice
        self.me.s = {"sources": []}
        self.me._files = lambda s, b: take._files(self.me, s, b)
        for src in (2, 5, 9):
            s = {"n": src, "key": "x", "done": {}, "blocks": [[0.0, 30.0], [30.0, 60.0], [60.0, 90.0]]}
            self.me.s["sources"].append(s)
            for b, (a, e) in enumerate(s["blocks"]):
                y, out, at = np.zeros(int((e - a) * self.SR), np.float32), [], a + 1.0
                while at < e - 7:
                    size = float(r.uniform(1.6, 6.5))
                    i, n = round((at + .1 - a) * self.SR), int((size - .22) * self.SR)  # la limpieza deja silencio de verdad a los lados
                    y[i:i + n] = .3 * np.sin(2 * np.pi * r.uniform(110, 330) * np.arange(n) / self.SR) * (.6 + .4 * np.sin(np.arange(n) / 3000))
                    out.append({"start": round(at, 3), "end": round(at + size, 3), "seconds": size, "label": "good" if len(out) % 4 != 1 else "out", "level_db": -12.0})
                    at += size + float(r.uniform(.5, 2))
                take._write_block(self.me, s, b, self.SR, y, out, {})
        self.me._load = lambda p: take._load(self.me, p)
        files = take._assemble(self.me, [p for i, p in enumerate(take._phrases(self.me)) if p["label"] != "out" and i % 5 != 2])
        ids, rep = dataset.prepare_audio(files, 32000, os.path.join(self.d, "dataset"))
        dataset.write_filelist(os.path.join(self.d, "dataset"), "32k", ids, [], rep)
        self.state = {"format": 1, "selection": {"files": [f.replace("/", "\\") if i else f for i, f in enumerate(files)]}, "sources": [
            {"n": n, "title": t, "path": "C:\\Canciones\\" + t + ".mp3"} for n, t in ((2, "Uno 97bpm"), (5, "Dos"), (9, "Tres"))], "parked": []}
        self.apunta()
        return rep

    def apunta(self):
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(self.state, f)

    def test_voces_de_la_1_14(self):
        """No apuntaban de dónde salía cada frase. Con lo que hay en su carpeta sale lo mismo que se apunta ahora, frase por frase."""
        rep = self.entrena()
        where, pulses, heard = manner.places(self.d, rep)
        self.assertEqual((sorted({v[0] for v in where.values()}), pulses, {k: v["bpm"] for k, v in heard.items()}), ([2, 5, 9], {}, {2: 97.0, 5: None, 9: None}))
        self.assertGreater(len(where), 20)
        old = {k: v for k, v in rep.items() if k != "chunks"}
        os.remove(self.me.sub("elegidas", "mapa.json"))
        again = manner.places(self.d, old)
        self.assertEqual({k: v[0] for k, v in again[0].items()}, {k: v[0] for k, v in where.items()})
        self.assertLess(max(abs(again[0][k][1] - where[k][1]) for k in where), .012)
        self.assertEqual(again[1:], (pulses, heard))
        # Si se eligieron otras frases después de entrenar, o falta algo, no se sabe; y lo demás del perfil sale igual.
        self.state["selection"]["files"].reverse()
        self.apunta()
        self.assertEqual(manner.places(self.d, old), ({}, {}, {}))
        self.state["selection"]["files"].reverse()
        self.state["dataset"] = {"selection": dict(self.state["selection"], key="otra")}
        self.apunta()
        self.assertEqual((manner.places(self.d, old), manner.places(self.d, rep)), (({}, {}, {}),) * 2)
        del self.state["dataset"]
        self.apunta()
        self.assertEqual(manner.places(self.d, old)[0], again[0])
        for gone in (self.me.sub("elegidas", "voz_002.wav"), self.me.sub("frases", "005_b0001.json"), self.me.sub("limpias", "009_b0000.wav"),
                     os.path.join(self.d, "auto.json")):
            os.rename(gone, gone + "x")
            self.assertEqual(manner.places(self.d, old), ({}, {}, {}), gone)
            os.rename(gone + "x", gone)

    def test_lo_que_no_se_sabe_no_se_mezcla(self):
        """Una frase sin apuntar no puede caer en la canción que lleva el número de su archivo."""
        rep = self.entrena()
        for k in ("2b_f0nsf",):
            os.makedirs(os.path.join(self.d, "dataset", k))
        ids = dataset.read_filelist(os.path.join(self.d, "dataset"))["train"]
        for pid in ids:
            np.save(os.path.join(self.d, "dataset", "2b_f0nsf", pid + ".npy"), np.full(400, 200.0, np.float32))
        where = manner.places(self.d, rep)[0]
        lost = sorted(where)[0]
        del where[lost]
        self.assertEqual({t["src"] for t in manner.takes_of(os.path.join(self.d, "dataset"), ids, where)}, {2, 5, 9, -1 - lost[0]})

    def test_entrenada_a_mano(self):
        """Sin la carpeta «auto», cada archivo es una grabación seguida: se sabe el segundo de cada frase."""
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(manner.places(d, {"chunks": {"0_0": .5, "0_3": 9.25, "2_1": 4.0}}),
                             ({(0, 0): (0, .5), (0, 3): (0, 9.25), (2, 1): (2, 4.0)}, {}, {0: {}, 2: {}}))
            self.assertEqual(manner.places(d, {}), ({}, {}, {}))

    def test_se_apunta_lo_que_se_oye(self):
        """Al escuchar una canción se guardan los golpes de siempre y, aparte, lo que hace falta para contarla. Una voz entrenada antes, si la canción sigue ahí, la
        vuelve a escuchar; si falla, se queda con lo que tenía."""
        r, path = np.random.default_rng(33), os.path.join(self.d, "cancion.wav")
        x = (.01 * r.standard_normal(14 * self.SR)).astype(np.float32)
        for k in range(0, 14 * self.SR - 2400, self.SR // 2):
            x[k:k + 2400] += (.5 * r.standard_normal(2400) * np.exp(-np.arange(2400) / 500)).astype(np.float32)
        with WavWriter(path, self.SR) as w:
            w.write(x)
        s = {"n": 7, "path": path, "title": "Canción", "mark": autovoice.AutoVoice._mark(path), "report": {"music": {"db": -3}}}
        self.me._beats = lambda *a, **k: autovoice.AutoVoice._beats(self.me, *a, **k)
        self.me._beats(s, s["report"])
        self.assertEqual(sorted(os.listdir(self.me.sub("niveles"))), ["007_compas.npz", "007_golpes.npy"], self.said)
        env = np.load(self.me.sub("niveles", "007_golpes.npy"))
        with np.load(self.me.sub("niveles", "007_compas.npz")) as z:
            self.assertTrue(np.array_equal(z["env"], env) and len(z.files) > 1)
        self.assertGreater(len(env), 1390)
        # Entrenada con la 1.17: solo tiene los golpes.
        os.remove(self.me.sub("niveles", "007_compas.npz"))
        self.me.s = {"selection": {"by": {"7": 60.0}}, "sources": [s, {"n": 8, "path": path, "title": "Sin elegir", "mark": s["mark"], "report": s["report"]}]}
        with mock.patch.object(bars, "Ear", side_effect=MemoryError()):
            autovoice.AutoVoice._hear_again(self.me)
        self.assertEqual(os.listdir(self.me.sub("niveles")), ["007_golpes.npy"])
        for gone in (dict(s, mark=[1, 2]), dict(s, path=path + "x"), dict(s, report={"music": None}), dict(s, report=None)):
            self.me.s["sources"][0] = gone
            autovoice.AutoVoice._hear_again(self.me)
            self.assertEqual(os.listdir(self.me.sub("niveles")), ["007_golpes.npy"])
        self.me.s["sources"][0] = s
        autovoice.AutoVoice._hear_again(self.me)
        self.assertEqual(sorted(os.listdir(self.me.sub("niveles"))), ["007_compas.npz", "007_golpes.npy"])
        self.said.clear()
        autovoice.AutoVoice._hear_again(self.me)
        self.assertEqual(self.said, [])  # ya está: no se escucha otra vez
        # Un archivo a medias por un apagón: vale el otro.
        with open(self.me.sub("niveles", "007_compas.npz"), "r+b") as f:
            f.truncate(300)
        with mock.patch.object(manner, "_traced", return_value=({"0_0": 0.0}, [[0, 0.0, 7, 0.0, 9.0]])):
            _where, _pulses, heard = manner.places(self.d, {})
        self.assertTrue(np.array_equal(heard[7]["env"], env))
        self.assertEqual(set(heard[7]), {"env", "bpm"})


if __name__ == "__main__":
    unittest.main()
