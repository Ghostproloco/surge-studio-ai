"""Pruebas del cantante (python -m unittest desde ai/worker): cómo se mueve el tono, la fuerza, la respiración, y cómo se
juntan las líneas en la pista. Sin modelos: la voz guía y la voz entrenada son señales calculadas aquí.
"""
import copy
import errno
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

from surge_voice import expression as ex, guide as gd, singer  # noqa: E402
from surge_voice.autobase import UserError  # noqa: E402
from surge_voice.wavstream import WavReader  # noqa: E402

PLAIN = ex.Style(glide=0, vibrato=0, tune=0, energy=0, breath=0, loose=0)
SONG = ex.Style(glide=.5, vibrato=.5, tune=.2, energy=.6, breath=.6, loose=.3)


def hz(midi):
    return 440 * 2 ** ((midi - 69) / 12)


def line(name="l1", start=1.0, d=.4, midi=(57, 59, 60, 57), words=("k a n", "t a", "l u", "s a"), **more):
    """Una línea como la que manda la app. Las sílabas pares van acentuadas."""
    out, t = [], start
    for i, (p, m) in enumerate(zip(words, midi, strict=True)):
        p, long = p.split(), d[i] if isinstance(d, (list, tuple)) else d
        core = max(k for k, x in enumerate(p) if x in "aeiou")
        out.append({"text": "".join(p), "word": i // 2, "phones": p, "stress": i % 2 == 1, "core": core, "notes": [{"t": round(t, 5), "d": long, "midi": m, "vel": .8 if i % 2 else .6}]})
        t += long
    return dict({"id": name, "text": "canta luz", "delivery": "sung", "syllables": out}, **more)


def curve(data, style=SONG, delivery="sung", seed=1, **more):
    s = ex.read_syllables(data)
    pieces = gd.timing(s)
    t = np.arange(0, s[-1]["notes"][-1][1] + .4, .01) + .005
    f = ex.pitch(s, pieces, t, style, delivery, np.random.default_rng(seed), **more)
    return t, np.where(f > 0, 69 + 12 * np.log2(np.maximum(f, 1) / 440), np.nan), pieces


class PitchTest(unittest.TestCase):
    def test_llega_a_tiempo_a_la_vocal(self):
        for d in (.6, .3, .15):
            t, m, _ = curve(line(d=d, words=("l a", "m a", "n a", "l a"), midi=(55, 60, 53, 57)))
            for i, want in enumerate((60, 53, 57), 1):
                a = 1.0 + i * d
                k = (t > a + .06) & (t < a + max(.09, .5 * d))
                self.assertLess(abs(np.nanmedian(m[k]) - want), .45, (d, i))
            before = (t > 1.0 + .3 * d) & (t < 1.0 + .6 * d)
            self.assertLess(abs(np.nanmedian(m[before]) - 55), .45)  # y no se va antes de tiempo

    def test_las_sordas_y_los_huecos_no_tienen_tono(self):
        data = line(words=("s a", "t a", "k a s", "f a"))
        for n in data["syllables"][3]["notes"]:
            n["t"] += .6
        t, m, pieces = curve(data)
        on = ex.voiced(pieces, t)
        np.testing.assert_array_equal(np.isnan(m), ~on)
        for p, a, b, _i, _core in pieces:
            k = (t > a + .001) & (t < b - .001)
            self.assertTrue(np.isnan(m[k]).all() if p in gd.UNVOICED else not np.isnan(m[k]).any(), p)
        self.assertTrue(np.isnan(m[(t > 2.35) & (t < 2.6)]).all())

    def test_vibrato_tarde_creciendo_y_solo_en_las_largas(self):
        style = ex.Style(glide=0, vibrato=.8, tune=0, energy=0, breath=0, loose=0)
        t, m, _ = curve(line(words=("l a", "l a"), midi=(57, 57), d=(.45, 2.5)), style)
        swing = lambda a, b: np.nanmax(m[(t > a) & (t < b)]) - np.nanmin(m[(t > a) & (t < b)])
        self.assertLess(swing(1.1, 1.4), .3)        # corta: nada
        self.assertLess(swing(1.55, 1.95), .3)      # la larga empieza recta
        self.assertGreater(swing(3.2, 3.6), .8)     # y ya se mueve
        self.assertLess(swing(2.15, 2.45), swing(3.2, 3.6))
        part = m[(t > 2.9) & (t < 3.8)] - 57
        turns = np.sum(np.diff(np.sign(part - part.mean())) != 0) / 2 / .9
        self.assertTrue(4.5 < turns < 7.5, turns)

    def test_autotune_duro_son_escalones(self):
        data = line(words=("l a", "m a", "n a", "l a"), midi=(55, 60, 53, 57))
        hard, soft = (ex.Style(glide=.6, vibrato=.8, tune=x, energy=0, breath=0, loose=1) for x in (1, 0))
        m = curve(data, hard)[1]
        m = m[~np.isnan(m)]
        self.assertTrue(np.isin(np.round(m, 6), (55, 60, 53, 57)).all())
        self.assertEqual(int((np.diff(m) != 0).sum()), 3)
        free = curve(data, soft)[1]
        off = lambda x: np.nanmean(np.abs(x - np.round(x)))
        mid = curve(data, ex.Style(glide=.6, vibrato=.8, tune=.7, energy=0, breath=0, loose=1))[1]
        self.assertGreater(off(free), 1.5 * off(mid))

    def test_cae_al_final_y_se_queda_abajo(self):
        t, m, _ = curve(line(words=("l a", "l a"), midi=(57, 57), d=(.4, .8)), ex.Style(glide=.5, vibrato=0, tune=.2, loose=0))
        end = m[(t > 2.2) & (t < 2.2 + ex.TAIL - .01)]
        self.assertFalse(np.isnan(end).any())
        self.assertLess(end[-1], 56.8)
        self.assertLess(np.diff(end).max(), .05)  # nunca vuelve a subir

    def test_el_rap_no_es_una_linea_recta(self):
        data = line(words=("l a", "m a", "n a", "l a"), midi=(50, 50, 50, 50), d=.2)
        t, m, _ = curve(data, delivery="spoken")
        self.assertGreater(np.nanmax(m) - np.nanmin(m), 2.0)
        inside = lambda i: np.nanmean(m[(t > 1 + .2 * i + .05) & (t < 1 + .2 * i + .15)])
        self.assertGreater(inside(1), inside(0) + .5)  # la acentuada, más arriba
        tail = lambda q: np.nanmean(curve(data, delivery="spoken", question=q)[1][(t > 1.78) & (t < 1.9)])
        self.assertGreater(tail(True), tail(False) + 2)

    def test_misma_semilla_misma_toma(self):
        a, b, c = (curve(line(), seed=k)[1] for k in (1, 1, 2))
        np.testing.assert_array_equal(a, b)
        self.assertGreater(np.nanmax(np.abs(a - c)), .05)

    def test_un_doble_no_calca_ni_con_autotune(self):
        hard = ex.Style(tune=1)
        a, b = curve(line(), hard)[1], curve(line(), hard, double=True)[1]
        off = np.nanmean(np.abs(a - b))
        self.assertTrue(.01 < off < .2, off)


class TimeTest(unittest.TestCase):
    def test_sin_soltura_no_se_mueve_nada(self):
        s = ex.read_syllables(line())
        got = [x["notes"][0] for x in ex.humanize(s, PLAIN, "sung", np.random.default_rng(1))]
        np.testing.assert_allclose(got, [x["notes"][0] for x in s], atol=1e-9)

    def test_se_aparta_poco_y_menos_en_lo_rapido(self):
        move = {}
        for d in (.5, .12):
            s, off = ex.read_syllables(line(d=d)), []
            for k in range(60):
                h = ex.humanize(s, ex.Style(loose=1), "sung", np.random.default_rng(k))
                flat = [n for x in h for n in x["notes"]]
                for a, b in zip(flat, flat[1:]):
                    self.assertAlmostEqual(a[1], b[0], 9)  # iban ligadas y siguen ligadas
                    self.assertGreater(a[1], a[0])
                off += [x["notes"][0][0] - y["notes"][0][0] for x, y in zip(h, s)]
            move[d] = np.std(off)
            self.assertLess(np.abs(off).max(), .12 * d + 1e-9)
        self.assertGreater(move[.5], .006)
        self.assertLess(move[.12], .7 * move[.5])

    def test_un_doble_siempre_se_aparta(self):
        s = ex.read_syllables(line(d=.5))
        one, other = ([x["notes"][0][0] - y["notes"][0][0] for x, y in zip(ex.humanize(s, PLAIN, "sung", np.random.default_rng(k), double=True), s)] for k in (1, 2))
        self.assertGreater(np.abs(np.subtract(one, other)).max(), .004)  # ni los dos dobles van a la vez
        off = []
        for k in range(200):
            h = ex.humanize(s, PLAIN, "sung", np.random.default_rng(k), double=True)
            off.append([x["notes"][0][0] - y["notes"][0][0] for x, y in zip(h, s)])
            self.assertGreater(np.abs(off[-1]).max(), .002)
            self.assertLess(h[-1]["notes"][-1][1], s[-1]["notes"][-1][1] - .009)  # y suelta antes
        self.assertTrue(.004 < np.std(off) < .012 and 0 < np.mean(off) < .006)

    def test_peticiones_mal_hechas(self):
        bad = line()
        bad["syllables"][1]["notes"][0]["t"] = .99
        with self.assertRaisesRegex(ValueError, "fuera de orden"):
            ex.read_syllables(bad)
        with self.assertRaisesRegex(ValueError, "no tiene ninguna nota"):
            ex.read_syllables({"syllables": []})
        bad = line()
        bad["syllables"][0]["phones"] = []
        with self.assertRaisesRegex(ValueError, "le faltan los sonidos"):
            ex.read_syllables(bad)
        bad = line()
        bad["syllables"][0].update(text="s", phones=["s"], core=0)
        with self.assertRaisesRegex(ValueError, "a la sílaba «s» le falta una vocal"):
            ex.read_syllables(bad)
        old = line()
        for s in old["syllables"]:
            del s["core"]  # sin ese campo se busca la vocal
        self.assertEqual([s["core"] for s in ex.read_syllables(old)], [1, 1, 1, 1])


class ForceTest(unittest.TestCase):
    def test_acentos_y_energia(self):
        s = ex.read_syllables(line())
        pieces, t = gd.timing(s), np.arange(0, 3, .01)
        def step(energy):
            g = ex.strength(s, pieces, t, ex.Style(energy=energy), "sung", np.random.default_rng(1))
            level = [g[(t > 1.1 + .4 * i) & (t < 1.3 + .4 * i)].mean() for i in range(4)]
            return level[1] + level[3] - level[0] - level[2]
        self.assertGreater(step(.2), 1)
        self.assertGreater(step(1), step(.2) + 1)

    def test_respira_solo_si_cabe(self):
        size = {}
        for free in (.1, .15, .25, .5, 1.5):
            got = [ex.breath_before(5.0, free, .5, np.random.default_rng(k)) for k in range(40)]
            for start, long, level in filter(None, got):
                self.assertGreaterEqual(start, 5.0 - free - 1e-9)
                self.assertLess(start + long, 5.0 - .02)
                self.assertTrue(-32 < level < -20)
            size[free] = [b[1] for b in got if b]
        self.assertEqual((size[.1], size[.15]), ([], []))
        self.assertTrue(0 < len(size[.25]) < 40 and len(size[1.5]) == 40)  # con prisa, a veces; con sitio, siempre
        self.assertLess(np.mean(size[.25]), .7 * np.mean(size[1.5]))
        self.assertIsNone(ex.breath_before(5.0, 2.0, 0.0, np.random.default_rng(1)))

    def test_el_aire_es_aire(self):
        y = ex.breath_noise(.4, 24000, np.random.default_rng(3))
        self.assertEqual(len(y), 9600)
        self.assertLess(abs(y.mean()), .02)
        p = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
        r = np.fft.irfft(np.abs(np.fft.rfft(y, 1 << 15)) ** 2)
        self.assertLess(np.abs(r[80:400]).max() / r[0], .35)  # sin ningún tono dentro
        f = np.fft.rfftfreq(len(y), 1 / 24000)
        self.assertGreater(p[(f > 700) & (f < 4500)].sum(), 5 * p[f > 6000].sum())
        self.assertLess(np.sqrt((y[:800] ** 2).mean()), .3 * np.sqrt((y[4000:7000] ** 2).mean()))  # entra poco a poco


class TrackTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.path = os.path.join(self.dir.name, "voces", "principal.wav")

    def read(self):
        with WavReader(self.path) as r:
            return r.read(0, r.frames)[:, 0]

    def test_junta_las_lineas_en_su_sitio(self):
        t = singer.Track(self.path, 48000, 2.5)
        t.add(-100, np.full(1000, .5, np.float32))      # empieza antes de la pista: se corta
        t.add(48000, np.full(4800, .25, np.float32))
        t.add(50400, np.full(4800, .25, np.float32))    # pisa la cola de la anterior: se suman
        t.add(119000, np.full(4800, .1, np.float32))    # se pasa del final: se corta
        t.finish()
        self.assertFalse(os.path.exists(self.path))     # hasta el final no tiene su nombre
        singer.publish([t])
        want = np.zeros(120000)
        want[:900], want[48000:52800], want[119000:] = .5, .25, .1
        want[50400:55200] += .25
        np.testing.assert_allclose(self.read(), want, atol=1e-6)
        self.assertAlmostEqual(t.peak, .5, 5)
        self.assertEqual(os.listdir(os.path.dirname(self.path)), ["principal.wav"])

    def test_nunca_pasa_del_final(self):
        t = singer.Track(self.path, 48000, 1.0)
        t.add(0, np.full(100, .5, np.float32))
        t.add(96000, np.full(100, .5, np.float32))  # una línea que empieza cuando la canción ya se ha acabado
        t.finish()
        singer.publish([t])
        y = self.read()
        self.assertEqual((len(y), np.count_nonzero(y)), (48000, 100))

    def test_nunca_llega_al_tope_ni_recorta(self):
        n = np.arange(48000)
        x = (np.sin(2 * np.pi * 200 * n / 48000) * np.where((n > 20000) & (n < 24000), 1.6, .5)).astype(np.float32)
        y = singer.limit(x, 48000)
        self.assertLessEqual(np.abs(y).max(), singer.PEAK + 1e-6)
        np.testing.assert_array_equal(y[:19000], x[:19000])  # lo que no pasa se queda igual
        p = np.abs(np.fft.rfft(y[20800:23200] * np.hanning(2400)))
        self.assertLess(p[25:].max(), .02 * p.max())         # bajar, no recortar: sin armónicos nuevos

    def test_descartar_no_deja_nada(self):
        t = singer.Track(self.path, 48000, 1)
        t.add(0, np.zeros(10, np.float32))
        t.drop()
        self.assertEqual(os.listdir(os.path.dirname(self.path)), [])


class FakeGuide:
    """Canta con una sierra donde hay voz y con ruido en las sordas."""
    voices = {"ariadne": 5, "otra": 3}

    def __init__(self, fail=()):
        self.calls, self.fail = [], fail

    def sing(self, syllables, voice, mode, seed):
        self.calls.append((voice, mode, seed, [n[2] for s in syllables for n in s["notes"]]))
        if "".join(syllables[0]["phones"]) in self.fail:
            raise self.fail["".join(syllables[0]["phones"])] if isinstance(self.fail, dict) else RuntimeError("fallo de prueba")
        pieces = gd.timing(syllables)
        t0 = pieces[0][1] - gd.LEAD
        t = np.arange(int((pieces[-1][2] + .3 - t0) * gd.SR)) / gd.SR + t0
        rng, y = np.random.default_rng(seed), np.zeros(len(t))
        for p, a, b, i, _core in pieces:
            k = (t >= a) & (t < b)
            y[k] = .05 * rng.standard_normal(k.sum()) if p in gd.UNVOICED else .3 * (((t[k] - t0) * hz(syllables[i]["notes"][0][2])) % 1 - .5)
        return y.astype(np.float32), t0


class FakeVoice:
    """Un tono puro que sigue el que se le pide, con la fuerza de la guía, algo de continua y ruido donde no hay tono."""
    device = "cpu"

    def __init__(self, known=None, fail=(), flat=0.0, loud=(), look=lambda: None):
        """`flat`: qué parte de la diferencia de fuerza entre sílabas se come; `loud`: dB de más con los que saca cada línea;
        `look`: algo que mirar en cada línea."""
        self.range, self.calls, self.fail, self.flat, self.loud, self.look = known, [], fail, flat, loud, look

    def convert(self, audio, sr, pitch, act, seed, out_sr):
        self.look()
        self.calls.append((audio, pitch, act, seed))
        if len(self.calls) - 1 in self.fail:
            raise RuntimeError("fallo de prueba")
        n = len(audio) * out_sr // sr
        f = np.repeat(pitch, out_sr // 100)[:n]
        level = np.sqrt(np.convolve(audio ** 2, np.ones(480) / 480, "same"))
        level = np.interp(np.arange(n) / out_sr, np.arange(len(audio)) / sr, level)
        slow = np.sqrt(np.convolve(level ** 2, np.ones(out_sr // 10) / (out_sr // 10), "same")) + 1e-3
        level = level * (np.sqrt((level ** 2).mean()) / slow) ** self.flat
        level = level * 10 ** (sum(self.loud[len(self.calls) - 1: len(self.calls)]) / 20)
        noise = np.random.default_rng(seed).standard_normal(n)
        return ((np.where(f > 0, np.sin(2 * np.pi * np.cumsum(f) / out_sr) * 1.414, noise) * level + .02) * np.interp(np.arange(n) / (out_sr / 100), np.arange(len(act)), act)).astype(np.float32)


class Sing(unittest.TestCase):
    """Lo que hace falta para cantar una petición de prueba en una carpeta suya."""

    LINES = [line("v1", 1.0), line("v2", 3.4, midi=(60, 62, 64, 60)), line("v3", 5.6)]

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def request(self, parts, **more):
        out = []
        for name, role, lines in parts:
            out.append({"id": name, "role": role, "output": os.path.join(self.dir.name, name + ".wav"), "lines": copy.deepcopy(lines)})
        return dict({"seconds": 8.0, "out_sr": 48000, "seed": 7, "parts": out, "style": {"glide": .4, "vibrato": .4, "tune": .3, "energy": .6, "breath": .6, "loose": .3}}, **more)

    def sing(self, req, guide=None, voice=None, **more):
        self.events, self.guide, self.voice = [], guide or FakeGuide(), voice or FakeVoice()
        out = singer.Singer(req, lambda **e: self.events.append(e), **more).run(lambda: self.guide, lambda: self.voice)
        audio = {}
        for p in out["parts"]:
            with WavReader(p["output"]) as r:
                audio[p["id"]] = r.read(0, r.frames)[:, 0]
        return out, audio


class SingerTest(Sing):
    def test_una_pista_limpia_por_parte(self):
        out, audio = self.sing(self.request([("principal", "lead", self.LINES), ("doble-izq", "double", self.LINES[1:2])]))
        self.assertEqual([(p["id"], p["seconds"], p["lines"]) for p in out["parts"]], [("principal", 8.0, 3), ("doble-izq", 8.0, 1)])
        self.assertEqual((out["warnings"], out["failed"]), ([], 0))
        for p in out["parts"]:
            y = audio[p["id"]]
            self.assertEqual(len(y), 384000)
            self.assertAlmostEqual(p["peak"], np.abs(y).max(), 3)
            self.assertTrue(.05 < p["peak"] < singer.PEAK + 1e-3)
            self.assertLess(abs(y.mean()), 1e-5)  # sin continua, aunque la voz la traiga
        y = audio["principal"]
        for a, b in ((0, .2), (2.8, 2.88), (7.4, 8.0)):
            self.assertTrue((y[int(a * 48000): int(b * 48000)] == 0).all(), (a, b))  # silencio de verdad
        states = [(e["part"], e["id"], e["state"]) for e in self.events if e["event"] == "line"]
        self.assertEqual(states.count(("principal", "v2", "done")), 1)
        self.assertLess(states.index(("principal", "v1", "singing")), states.index(("principal", "v1", "done")))
        steps = [e["value"] for e in self.events if e["event"] == "progress"]
        self.assertEqual(steps, sorted(steps))
        self.assertEqual(steps[-1], 1.0)
        left = [e["eta"] for e in self.events if "eta" in e]
        self.assertTrue(len(left) == 4 and left[-1] == 0 and min(left) >= 0, left)  # lo que falta, tras cada línea

    def test_da_igual_el_orden_en_que_lleguen(self):
        want = self.sing(self.request([("principal", "lead", self.LINES)]))[1]["principal"]
        got = self.sing(self.request([("principal", "lead", self.LINES[::-1])]))[1]["principal"]
        np.testing.assert_array_equal(got, want)

    def test_el_tono_es_el_de_la_partitura(self):
        self.sing(self.request([("principal", "lead", self.LINES)]))
        for (_audio, pitch, _act, _seed), data in zip(self.voice.calls, self.LINES, strict=True):
            m = 69 + 12 * np.log2(pitch[pitch > 0] / 440)
            notes = [s["notes"][0]["midi"] for s in data["syllables"]]
            self.assertTrue(min(notes) - 2.5 < m.min() and m.max() < max(notes) + 1.5)
        heard = np.array(self.guide.calls[1][3])
        np.testing.assert_allclose(np.diff(heard), singer.FOLLOW * np.diff((60, 62, 64, 60)))  # la guía: lo mismo, más recogido
        self.assertLess(abs(heard.mean() - singer.CENTER), 1.5)  # y donde le es cómodo

    def test_un_adorno_es_una_sola_vocal(self):
        data = copy.deepcopy(self.LINES[0])
        t = data["syllables"][3]["notes"][0]["t"]
        data["syllables"][3]["notes"] = [{"t": t, "d": .3, "midi": 57, "vel": .8}, {"t": t + .3, "d": .3, "midi": 60, "vel": .8}, {"t": t + .6, "d": .6, "midi": 55, "vel": .8}]
        self.sing(self.request([("principal", "lead", [data])]))
        self.assertEqual(len(self.guide.calls[0][3]), 4)  # la guía aguanta la vocal sin cerrar la boca...
        pitch, line_ = self.voice.calls[0][1], singer.Line(data, "principal", "lead", ex.Style(), 7)
        for at, want in ((t + .2, 57), (t + .5, 60), (t + 1.0, 55)):  # ...y las notas las pone el tono
            self.assertLess(abs(69 + 12 * np.log2(pitch[int(at * 100) - line_.at] / 440) - want), .7)

    def test_repetir_una_linea_encaja(self):
        _, audio = self.sing(self.request([("principal", "lead", self.LINES)]))
        only = copy.deepcopy(self.LINES[1])
        for s in only["syllables"]:
            s["notes"][0]["t"] = round(s["notes"][0]["t"] - 2.0, 5)  # la app manda un trozo que empieza más tarde
        only["gap"] = 3.4 - 2.6
        _, alone = self.sing(self.request([("principal", "lead", [only])], seconds=5.0))
        a, b = audio["principal"][134400:244800], alone["principal"][38400:148800]  # de 2,8 a 5,1 s de la canción
        self.assertGreater(np.abs(a).max(), .05)
        np.testing.assert_allclose(a, b, atol=2e-3)

    def test_otra_toma_es_otra(self):
        first = self.sing(self.request([("principal", "lead", self.LINES)]))[1]["principal"]
        same = self.sing(self.request([("principal", "lead", self.LINES)]))[1]["principal"]
        np.testing.assert_array_equal(first, same)
        lines = copy.deepcopy(self.LINES)
        lines[1]["take"] = 1
        other = self.sing(self.request([("principal", "lead", lines)]))[1]["principal"]
        cut = int(2.8 * 48000)
        np.testing.assert_array_equal(first[:cut], other[:cut])  # las demás no cambian
        self.assertGreater(np.abs(first[cut: 5 * 48000] - other[cut: 5 * 48000]).max(), .05)
        self.assertGreater(np.abs(first - self.sing(self.request([("principal", "lead", self.LINES)], seed=8))[1]["principal"]).max(), .05)

    def test_dobles_distintos_y_coros_juntos(self):
        high = [line("v1", 1.0, midi=(61, 63, 64, 61))]
        low = [line("v1", 1.0, midi=(53, 55, 57, 53))]
        parts = [("principal", "lead", self.LINES[:1]), ("doble-izq", "double", self.LINES[:1]), ("doble-der", "double", self.LINES[:1]), ("coro-alto", "harmony", high), ("coro-bajo", "harmony", low)]
        self.sing(self.request(parts))
        self.assertEqual(len(self.guide.calls), 4)  # el segundo coro aprovecha la guía del primero
        self.assertEqual(len({c[2] for c in self.guide.calls}), 4)
        lead, left, right, top, bottom = self.voice.calls
        starts = [np.flatnonzero(c[1] > 0)[0] for c in (lead, left, right)]
        for a, b in ((lead, left), (lead, right), (left, right)):
            n = min(len(a[1]), len(b[1]))
            self.assertGreater(np.abs(a[1][-n:] - b[1][-n:]).max(), 1)
        self.assertEqual(len(starts), 3)
        np.testing.assert_array_equal(top[1] > 0, bottom[1] > 0)  # los coros abren y cierran a la vez
        ratio = 12 * np.log2(top[1][top[1] > 0] / bottom[1][bottom[1] > 0])
        self.assertTrue(6 < np.median(ratio) < 9)
        self.assertGreater(np.std(ratio), .05)                    # pero no son una copia corrida

    def test_los_coros_comparten_guia_aunque_no_entren_a_la_vez(self):
        low = copy.deepcopy(self.LINES[0])
        for s in low["syllables"]:
            s["notes"][0].update(t=round(s["notes"][0]["t"] + .007, 5), midi=s["notes"][0]["midi"] - 5)
        _, audio = self.sing(self.request([("coro-alto", "harmony", self.LINES[:1]), ("coro-bajo", "harmony", [low])], style={"breath": 0}))
        self.assertEqual((len(self.guide.calls), len(self.voice.calls)), (1, 2))
        first = [np.flatnonzero(np.abs(audio[n]) > .02)[0] / 48 for n in ("coro-alto", "coro-bajo")]
        self.assertTrue(0 < first[1] - first[0] < 14, first)  # cada uno en su sitio

    def test_una_linea_mala_no_tira_las_demas(self):
        lines = copy.deepcopy(self.LINES)
        lines[0]["syllables"][0]["phones"] = []                          # mal hecha
        lines[1]["syllables"][0]["phones"] = ["p", "a", "n"]             # la guía falla
        out, audio = self.sing(self.request([("principal", "lead", lines + [line("v4", 7.0, d=.15)])]), FakeGuide(fail=("pan",)), FakeVoice(fail=(1,)))
        self.assertEqual((out["parts"][0]["lines"], out["failed"], len(out["warnings"])), (1, 3, 3))
        bad = [e for e in self.events if e.get("state") == "error"]
        self.assertEqual([e["id"] for e in bad], ["v1", "v2", "v4"])
        for e in bad:
            self.assertRegex(e["message"], "No se ha podido cantar «canta luz» en «principal»: .*vuelve a cantarla")
        y = audio["principal"]
        self.assertTrue((y[: int(5.0 * 48000)] == 0).all())
        self.assertGreater(np.abs(y[int(5.6 * 48000): int(7 * 48000)]).max(), .05)

    def test_solo_respira_la_principal_y_donde_le_toca(self):
        """El aire suena, y empieza donde la app ya cambia el audio al repetir solo esta línea: a partir del 35 % del hueco."""
        style, rests = dict(self.request([])["style"], breath=1), (.4, .6, 1.0, 1.6)
        lines, t = [line("v0", .3)], .3 + 1.6
        for k, rest in enumerate(rests):  # con «s» delante: es la que más se adelanta a su nota
            lines.append(line("v%d" % (k + 1), t + rest, words=("s a n", "t a", "l u", "s a")))
            t += rest + 1.6
        parts = [(n, role, lines) for n, role in (("principal", "lead"), ("doble-izq", "double"), ("coro-alto", "harmony"))]
        for seed in range(3):
            req, breaths = self.request(parts, style=style, seconds=t + 1, seed=seed), 0
            _, audio = self.sing(req)
            for x, line_, rest in zip(lines[1:], singer.Singer(req, lambda **e: None).lines[1:], rests):
                if line_.breath:
                    breaths, (at, size, _) = breaths + 1, line_.breath
                    self.assertGreaterEqual(at, x["syllables"][0]["notes"][0]["t"] - .65 * rest - 1e-6, (seed, rest))
                    loud = {n: np.abs(y[int((at + .3 * size) * 48000): int((at + .8 * size) * 48000)]).max() for n, y in audio.items()}
                    self.assertGreater(loud["principal"], .003)
                    self.assertEqual((loud["doble-izq"], loud["coro-alto"]), (0, 0))
            self.assertGreaterEqual(breaths, 2)

    def test_los_dobles_y_coros_van_mas_tranquilos(self):
        """Las «s» de las voces de apoyo, más flojas: dos a destiempo se oyen como un tropiezo. Y con menos vibrato."""
        data = line("v1", 1.0, words=("s a", "s a", "s a", "s a"), midi=(57, 57, 57, 57), d=(.4, .4, .4, 2.4))
        style = {"glide": 0, "vibrato": .8, "tune": 0, "energy": 0, "breath": 0, "loose": 0}
        parts = [("principal", "lead", [data]), ("doble-izq", "double", [data]), ("coro-alto", "harmony", [data])]
        req = self.request(parts, style=style)
        job = singer.Singer(req, lambda **e: None)
        self.sing(req)
        hiss, swing = [], []
        for x, (audio, pitch, _act, _seed) in zip(job.lines, self.voice.calls, strict=True):
            level = lambda core: np.mean([10 * np.log10((audio[int((a + .02) * gd.SR) - x.at * 240: int((b - .02) * gd.SR) - x.at * 240] ** 2).mean())
                                          for _p, a, b, _i, k in x.pieces[1:] if k == core])
            hiss.append(level(False) - level(True))
            end = pitch[pitch > 0][-120:-30]
            swing.append(12 * np.log2(end.max() / end.min()))
        for k in (1, 2):
            self.assertTrue(2.5 < hiss[0] - hiss[k] < 7, hiss)
            self.assertLess(swing[k], .8 * swing[0])

    def test_la_fuerza_pedida_llega_aunque_la_voz_la_aplane(self):
        data = self.LINES[0]
        style = {"glide": 0, "vibrato": 0, "tune": 0, "energy": 1, "breath": 0, "loose": 0}
        def steps(voice):
            _, audio = self.sing(self.request([("principal", "lead", [data])], style=style), voice=voice)
            y, at = audio["principal"], [s["notes"][0]["t"] for s in data["syllables"]]
            level = [20 * np.log10(np.sqrt((y[int((t + .12) * 48000): int((t + .28) * 48000)] ** 2).mean())) for t in at]
            return level[1] + level[3] - level[0] - level[2]
        want = steps(FakeVoice())
        self.assertGreater(want, 5)
        self.assertGreater(steps(FakeVoice(flat=.35)), .8 * want)  # sin devolverla, llegaría un 65 %

    def test_si_fallan_todas_es_un_error(self):
        with self.assertRaisesRegex(UserError, "No se ha podido cantar"):
            self.sing(self.request([("principal", "lead", self.LINES)]), voice=FakeVoice(fail=(0, 1, 2)))
        self.assertEqual(os.listdir(self.dir.name), [])
        with self.assertRaisesRegex(UserError, "No hay ninguna línea"):
            self.sing(self.request([("principal", "lead", [])]))

    def place(self, low, high, lines=None):
        out, _ = self.sing(self.request([("principal", "lead", lines or self.LINES)]), voice=FakeVoice({"low": hz(low), "mid": hz((low + high) / 2), "high": hz(high)}))
        return out["range"], out["warnings"]

    def test_dice_donde_cae_la_cancion_en_la_voz(self):
        """Más agudo de lo que habló es lo normal al cantar: va en los datos, sin asustar."""
        where, warnings = self.place(50, 59)
        self.assertEqual(where, {"above_share": .5, "below_share": 0, "suggest_semitones": 0, "top_midi": 64, "bottom_midi": 57, "voice_high_midi": 59.0, "voice_low_midi": 50.0})
        self.assertEqual(warnings, [])
        self.assertEqual(self.place(58, 70)[0]["below_share"], .333)
        self.assertNotIn("range", self.sing(self.request([("principal", "lead", self.LINES)]))[0])  # de esta voz no se sabe

    def test_avisa_solo_si_va_a_sonar_forzada(self):
        high = 63 - singer.OVER  # una nota de cada doce pasa del límite
        where, warnings = self.place(high - 12, high)
        self.assertEqual((where["suggest_semitones"], len(warnings)), (-1, 1))
        self.assertRegex(warnings[0], r"^Un 8 % de lo cantado es demasiado agudo para esta voz: llega a Mi4 y ella practicó hasta \S+. Ahí sonará forzada. Prueba a bajar la canción 1 semitono.$")
        self.assertEqual(self.place(high - 11, high + 1)[1], [])  # justo en el límite, no
        where, warnings = self.place(59 + singer.UNDER, 80)
        self.assertEqual((where["suggest_semitones"], len(warnings)), (2, 1))
        self.assertRegex(warnings[0], "demasiado grave para esta voz: llega a La3 .*subir la canción 2 semitonos")
        short = copy.deepcopy(self.LINES)
        short[1]["syllables"][2]["notes"][0]["d"] = .06  # solo la roza un instante
        self.assertEqual(self.place(high - 12, high, short)[1], [])

    def test_no_manda_mover_una_cancion_que_no_cabe(self):
        wide = [line("v1", 1.0, midi=(44, 88, 100, 100))]  # moverla arregla una nota de las cuatro, no más
        where, warnings = self.place(60, 64, wide)
        self.assertEqual((where["suggest_semitones"], len(warnings)), (0, 1))
        self.assertRegex(warnings[0], "Ahí sonará forzada.$")

    def test_guia_desconocida_se_avisa(self):
        out, _ = self.sing(self.request([("principal", "lead", self.LINES[:1])], guide_voice="nadie"))
        self.assertRegex(out["warnings"][0], "«nadie» no existe")
        self.assertEqual(self.guide.calls[0][:2], ("ariadne", "sung"))
        self.assertEqual(self.sing(self.request([("principal", "lead", self.LINES[:1])], guide_voice="otra"))[0]["warnings"], [])
        self.assertEqual(self.guide.calls[0][0], "otra")
        for delivery, want in (("spoken", "rap"), ("melodic", "sung"), ("sung", "sung")):
            self.sing(self.request([("principal", "lead", [dict(self.LINES[0], delivery=delivery)])]))
            self.assertEqual(self.guide.calls[0][1], want)

    def test_todas_las_lineas_al_mismo_nivel(self):
        self.sing(self.request([("principal", "lead", self.LINES), ("coro-alto", "harmony", self.LINES[:1])]))
        level = []
        for audio, pitch, _act, _seed in self.voice.calls:
            k = np.repeat(pitch > 0, 240)[: len(audio)]
            level.append(10 * np.log10((audio[k] ** 2).mean()))
        self.assertLess(max(level) - min(level), 2.0)
        self.assertLess(abs(np.mean(level) - singer.LEVEL), 3.0)

    def test_y_salen_igual_aunque_la_voz_saque_una_mas_fuerte(self):
        _, audio = self.sing(self.request([("principal", "lead", self.LINES)]), voice=FakeVoice(loud=(6, -5, 0)))
        parts = [audio["principal"][int(t * 48000): int((t + 1.2) * 48000)] for t in (1.0, 3.4, 5.6)]
        level = [10 * np.log10((y ** 2).mean()) for y in parts]
        self.assertLess(max(level) - min(level), 1.5)


class SaveTest(Sing):
    """Los WAV: que lo que vaya a impedir guardarlos se sepa antes de cantar, y que se cambien todos o ninguno."""

    PARTS = [("principal", "lead", Sing.LINES[:1]), ("doble-izq", "double", Sing.LINES[:1])]

    def left(self):
        out = {}
        for n in os.listdir(self.dir.name):
            with open(os.path.join(self.dir.name, n), "rb") as f:
                out[n] = f.read(20)
        return out

    def old(self):
        for n in ("principal", "doble-izq"):
            with open(os.path.join(self.dir.name, n + ".wav"), "wb") as f:
                f.write(n.encode())
        return self.left()

    def fails(self, req, want, **more):
        """Falla con ese mensaje y devuelve si la guía llegó a cantar."""
        with self.assertRaisesRegex(UserError, want):
            self.sing(req, **more)
        return bool(self.guide.calls)

    def test_se_sabe_antes_de_cantar(self):
        old = self.old()
        req = lambda: self.request(self.PARTS)
        lost = req()
        del lost["parts"][1]["output"]
        same = req()
        same["parts"][1]["output"] = os.path.join(self.dir.name, "voces", "..", "principal.wav")
        twins = req()
        twins["parts"][1]["id"] = "principal"
        for bad in (lost, same, twins):
            self.assertFalse(self.fails(bad, "necesita un nombre y un archivo solo para ella. Vuelve a crear la canción"))
        inside, folder = req(), req()
        inside["parts"][0]["output"] = os.path.join(self.dir.name, "principal.wav", "a.wav")  # la carpeta es un archivo
        folder["parts"][0]["output"] = os.path.join(self.dir.name, "carpeta.wav")
        self.assertFalse(self.fails(inside, "No se puede guardar «a.wav» en «.*principal.wav». Comprueba"))
        os.makedirs(folder["parts"][0]["output"])
        self.assertFalse(self.fails(folder, "No se puede guardar «carpeta.wav».*vuelve a cantarla"))
        os.rmdir(folder["parts"][0]["output"])
        with mock.patch.object(singer.shutil, "disk_usage", return_value=types.SimpleNamespace(free=52_000_000), create=True):
            self.assertFalse(self.fails(req(), "No queda sitio.*hacen falta 53 MB. Libera espacio"))  # 2 x 8 s x 48000 x 3 bytes y el margen
        busy = lambda path, mode: (_ for _ in ()).throw(PermissionError(errno.EACCES, "Permission denied"))
        with mock.patch.object(singer, "open", busy, create=True):
            self.assertFalse(self.fails(req(), "«principal.wav»: otro programa lo tiene abierto.*Ciérralo y vuelve a cantarla"))
        self.assertEqual(self.left(), old)

    def test_si_se_llena_el_disco_no_queda_nada_a_medias(self):
        with mock.patch.object(singer.WavWriter, "write", side_effect=OSError(errno.ENOSPC, "No space left on device")):
            self.fails(self.request(self.PARTS), "No queda sitio en el disco para guardar las voces. Libera espacio")
        self.assertEqual(self.left(), {})

    def test_o_se_cambian_todas_o_ninguna(self):
        """En Windows, un WAV abierto en otro programa no se deja cambiar: quedaba media canción nueva y media de antes."""
        old, real = self.old(), singer.replace
        for stuck in ("principal.wav", "doble-izq.wav"):
            for end in ("", ".part"):  # al apartar la de antes o al poner la nueva
                def busy(a, b, name=stuck + end):
                    if os.path.basename(a) == name:
                        raise PermissionError(errno.EACCES, "Permission denied")
                    real(a, b)

                with mock.patch.object(singer, "replace", busy):
                    self.assertTrue(self.fails(self.request(self.PARTS), "«%s»: otro programa lo tiene abierto.*Ciérralo" % stuck))
                self.assertEqual(self.left(), old)
        out, _ = self.sing(self.request(self.PARTS))
        self.assertEqual((len(out["parts"]), sorted(self.left())), (2, ["doble-izq.wav", "principal.wav"]))
        self.assertTrue(all(b.startswith(b"RIFF") for b in self.left().values()))

    def test_no_cambia_ninguna_hasta_tenerlas_todas(self):
        old, seen = self.old(), []
        look = lambda: seen.append({n: b for n, b in self.left().items() if not n.endswith(".part")})
        self.sing(self.request(self.PARTS), voice=FakeVoice(look=look), seal=look)
        self.assertEqual(seen, [old] * 3)  # en cada línea y justo antes de guardar

    def test_una_guia_danada_no_es_cosa_de_una_linea(self):
        guide = FakeGuide(fail={"kan": UserError("La voz guía está dañada. Vuelve a descargarla.")})
        self.fails(self.request([("principal", "lead", self.LINES)]), "La voz guía está dañada", guide=guide)
        self.assertEqual((len(self.guide.calls), self.left()), (1, {}))
        self.assertFalse([e for e in self.events if e.get("state") == "error"])


if __name__ == "__main__":
    unittest.main()
