"""Pruebas de la voz guía (python -m unittest desde ai/worker).

Casi todas usan una red de mentira que apunta lo que recibe: comprueban los tiempos, los sonidos y las tramas. Las que
cantan de verdad se ejecutan si SURGE_GUIDE_DIR apunta a la carpeta que deja «sing-get»; si no, se omiten.
"""
import hashlib
import json
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

from surge_voice import guide  # noqa: E402
from surge_voice.autobase import UserError  # noqa: E402

GUIDE = os.environ.get("SURGE_GUIDE_DIR", "")
HAS_GUIDE = bool(GUIDE) and not guide.broken(GUIDE)


def syllable(phones, t, d, midi=60, word=0, stress=False):
    """Una sílaba escrita corto: syllable("p a n", 1.0, .5)."""
    p = phones.split()
    return {"phones": p, "core": max(i for i, x in enumerate(p) if x in "aeiou"), "word": word, "stress": stress,
            "notes": [[t, t + d, midi]]}


def verse(d=.4, start=1.0):
    """«canta conmigo la mañana», seguido y con notas de `d` segundos."""
    data = (("k a n", 0, 0), ("t a", 0, 1), ("k o n", 1, 0), ("m i", 1, 1), ("g o", 1, 0), ("l a", 2, 0), ("m a", 3, 0), ("ny a", 3, 1), ("n a", 3, 0))
    return [syllable(p, start + i * d, d, 60 + i % 4, w, bool(s)) for i, (p, w, s) in enumerate(data)]


class FilesTest(unittest.TestCase):
    """Los archivos se comprueban enteros una vez, y otra solo si cambian."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.data = {"manifest.json": b"uno" * 100, "litert/red.tflite": b"dos" * 5000}
        files = {n: (len(b), hashlib.sha256(b).hexdigest()) for n, b in self.data.items()}
        patch = mock.patch.object(guide, "FILES", files)
        patch.start()
        self.addCleanup(patch.stop)

    def write(self, name, data):
        path = os.path.join(self.dir.name, *name.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def test_faltan_estan_y_no_se_vuelven_a_leer(self):
        self.assertEqual(guide.broken(self.dir.name), list(self.data))
        for n, b in self.data.items():
            self.write(n, b)
        self.assertEqual(guide.broken(self.dir.name), [])
        with mock.patch.object(guide, "fingerprint", side_effect=AssertionError("la huella no se recalcula")):
            self.assertEqual(guide.broken(self.dir.name), [])

    def test_un_archivo_cambiado_se_descubre(self):
        for n, b in self.data.items():
            self.write(n, b)
        self.assertEqual(guide.broken(self.dir.name), [])
        other = bytearray(self.data["litert/red.tflite"])
        other[7] ^= 1  # mismo tamaño, un solo bit distinto
        path = self.write("litert/red.tflite", bytes(other))
        os.utime(path, ns=(1, 1))
        self.assertEqual(guide.broken(self.dir.name), ["litert/red.tflite"])
        self.write("litert/red.tflite", self.data["litert/red.tflite"][:-1])
        self.assertEqual(guide.broken(self.dir.name), ["litert/red.tflite"])

    def test_carpeta_de_solo_lectura_y_apunte_roto(self):
        for n, b in self.data.items():
            self.write(n, b)
        os.mkdir(os.path.join(self.dir.name, guide.CHECKED))  # no se puede leer ni escribir el apunte
        self.assertEqual(guide.broken(self.dir.name), [])
        os.rmdir(os.path.join(self.dir.name, guide.CHECKED))
        self.write(guide.CHECKED, b"[1, 2")
        self.assertEqual(guide.broken(self.dir.name), [])


class TimingTest(unittest.TestCase):
    def test_sonidos_del_espanol(self):
        s = [syllable("d o", 0, .3), syllable("n d e", .3, .3, stress=True), syllable("b a", .6, .3, word=1), syllable("g a n", .9, .3, word=1),
             syllable("k a j", 1.2, .3, word=2), syllable("ch o", 1.5, .3, word=2), syllable("d a", 2.4, .3, word=3)]
        s[1]["phones"], s[1]["core"] = ["d", "e"], 1
        s[0]["phones"] = ["d", "o", "n"]
        got = ["".join(a) + "|" + c + "|" + "".join(z) for a, c, z in guide.sounds(s)]
        self.assertEqual(got[0], "d|o|n")
        self.assertEqual(got[1], "d|e|")          # detrás de n sigue siendo fuerte
        self.assertEqual(got[2], "β|a|")          # entre vocales se suaviza
        self.assertEqual(got[3], "ɣ|a|ŋ")         # lo que sigue es una k
        self.assertEqual(got[4], "k|a|ɪ")
        self.assertEqual(got[5], "tʃ|o|")
        self.assertEqual(got[6], "d|a|")          # detrás de un silencio vuelve a ser fuerte
        for a, b, gap, want in (("t e n", "g o", 0, "ŋ"), ("u n", "b e", 0, "m"), ("e n", "ch e", 0, "n"), ("e n", "a", 0, "n"), ("t e n", "g o", .5, "n")):
            s = [syllable(a, 0, .3), syllable(b, .3 + gap, .3, word=1)]
            self.assertEqual(guide.sounds(s)[0][2], [want], (a, b))

    def test_la_vocal_empieza_en_su_nota(self):
        for d in (.6, .25, .12, .08):
            s = verse(d)
            pieces = guide.timing(s)
            for a, b in zip(pieces, pieces[1:]):
                self.assertAlmostEqual(a[2], b[1], 6)  # seguidos, sin pisarse ni dejar hueco
                self.assertGreater(a[2], a[1])
            for _p, start, end, i, core in pieces:
                if core:
                    self.assertAlmostEqual(start, s[i]["notes"][0][0], 9)
                    self.assertGreaterEqual(end - start, (1 - guide.SHARE) * d - 1e-9)

    def test_con_hueco_las_consonantes_no_le_quitan_tiempo_a_la_vocal(self):
        s = [syllable("l a", 1.0, .3), syllable("t r a s", 1.8, .3, word=1)]
        pieces = guide.timing(s)
        self.assertAlmostEqual(pieces[1][2], 1.3)
        self.assertAlmostEqual(pieces[2][2] - pieces[2][1], guide.LENGTH["t"])

    def test_plan_suma_y_coloca(self):
        s = verse(.4)
        p = guide.plan(s)
        self.assertEqual(len(p["tokens"]), len(p["size"]))
        self.assertEqual(sum(p["size"]), len(p["melody"]))
        self.assertEqual(p["cuts"], [])
        start = np.concatenate([[0], np.cumsum(p["size"])]) * guide.FRAME + p["t0"]
        vowels = [k for k, t in enumerate(p["tokens"]) if t in guide.VOWELS]
        for k, y in zip(vowels, s, strict=True):
            self.assertLess(abs(start[k] - y["notes"][0][0]), .5 * guide.FRAME + 1e-9)
            self.assertEqual(p["tokens"][k - 1] == "ˈ", y["stress"])
        self.assertEqual([p["tokens"][i - 1] for i in p["words"]], [guide.SIL] * 3)
        frame = int(round((s[3]["notes"][0][0] + .2 - p["t0"]) / guide.FRAME))
        self.assertAlmostEqual(p["melody"][frame, 0] * 24 + 60, s[3]["notes"][0][2], 4)

    def test_las_notas_largas_se_acortan_y_se_reponen(self):
        s = [syllable("l u z", 1.0, 6.0, stress=True)]
        p = guide.plan(s)
        self.assertLess(sum(p["size"]) * guide.FRAME, guide.LONGEST + .7)
        x = np.sin(np.arange(sum(p["size"])) * .05)[None].repeat(24, 0)
        y = guide.stretch(x, p["cuts"])
        self.assertEqual(y.shape[1], sum(p["size"]) + sum(n for _, n in p["cuts"]))
        self.assertAlmostEqual((y.shape[1] - guide.TAIL) * guide.FRAME + p["t0"], 7.0, delta=.03)
        self.assertLess(np.abs(np.diff(y[0])).max(), .16)  # va y viene por lo que hay: nunca salta

    def test_una_vocal_que_se_corta_a_la_mitad_se_rehace(self):
        def sound(strength):
            t = np.arange(len(strength) * guide.HOP) / guide.SR
            return np.repeat(strength, guide.HOP) * np.sin(2 * np.pi * 1000 * t)

        at = lambda k: 1.0 + k * guide.FRAME  # noqa: E731
        pieces = [("m", at(5), at(10), 0, False), ("a", at(10), at(70), 0, True), ("n", at(70), at(75), 1, False), ("o", at(75), at(83), 1, True)]
        x = np.ones((1, 90))
        self.assertEqual(guide.hiccups(sound(x[0]), pieces, 1.0), [])
        for hole in ((24, 30), (50, 57)):  # más cerca de un lado o del otro
            y = x + np.arange(90) / 1e3
            y[:, slice(*hole)] = .1
            (first, last, a, b), = guide.hiccups(sound(y[0]), pieces, 1.0)
            self.assertTrue(first == 12 and last == 68 and hole[0] - 2 <= a <= hole[0] and hole[1] <= b <= hole[1] + 2, (a, b))
            z = guide.mend(y, first, last, a, b)
            self.assertEqual(guide.hiccups(sound(z[0]), pieces, 1.0), [])
            self.assertGreater(z[0, first:last].min(), .9)
            np.testing.assert_array_equal(np.delete(z, np.arange(a, b), 1), np.delete(y, np.arange(a, b), 1))  # lo demás, igual
            self.assertLess(np.abs(np.diff(z[0, a:b])).max(), 2e-3)  # yendo y viniendo, sin saltos
        y = x.copy()
        y[:, 10:14] = y[:, 66:] = y[:, 77:80] = .1  # al abrir, al cerrar o en una vocal corta es normal
        self.assertEqual(guide.hiccups(sound(y[0]), pieces, 1.0), [])

    def test_otra_vocal_dentro_de_una_sostenida_se_descubre(self):
        """«vuelve» con la «u» estirada, o «suaena»: odd() dice cuánto rato suena la otra."""
        t = np.arange(guide.SR) / guide.SR

        def vowel(formants):
            """Una vocal sencilla a 220 Hz: armónicos con las resonancias que se le dan."""
            f = 220 * np.arange(1, 50)
            gain = sum(a / (1 + ((f - c) / w) ** 2) for c, w, a in formants) + 1e-4
            return (np.cos(2 * np.pi * f[:, None] * t) * (gain / f ** .5)[:, None]).sum(0)

        u = vowel([(330, 60, 1), (750, 70, .5), (2700, 120, .02), (3700, 150, .02)])
        a = vowel([(780, 80, 1), (1500, 90, .7), (2800, 130, .1), (3900, 180, .1)])
        e = vowel([(480, 60, 1), (2150, 100, .3), (2900, 130, .25), (4000, 180, .15)])
        pieces = [("w", 0.0, .08, 0, False), ("e", .08, .9, 0, True)]
        for other in (u, a):
            for turn in (.1, .3, .6):
                mix = np.clip((t - turn) / .03 + .5, 0, 1)
                heard = guide.odd((other * (1 - mix) + e * mix).astype(np.float32), pieces, 0.0)
                self.assertAlmostEqual(heard, max(0.0, turn - .14), delta=.03)

    def test_las_frases_se_cortan_donde_se_respira(self):
        s = verse(.8) + [dict(x, word=x["word"] + 9) for x in verse(.8, 9.2)]
        parts = guide.phrases(s)
        self.assertEqual([len(p) for p in parts], [9, 9])
        parts = guide.phrases(verse(1.6))
        self.assertEqual(sum(map(len, parts)), 9)
        for a, b in zip(parts, parts[1:]):
            self.assertNotEqual(a[-1]["word"], b[0]["word"])
        self.assertEqual(guide.phrases(verse(.3)), [verse(.3)])


class FakeRunner:
    def __init__(self, details, answer, log):
        self.details, self.answer, self.log = details, answer, log

    def get_input_details(self):
        return self.details

    def __call__(self, **kw):
        self.log.append(kw)
        for k, v in kw.items():
            assert v.dtype == self.details[k]["dtype"] and v.shape == self.details[k]["shape"], (k, v.dtype, v.shape, self.details[k])
        return {"out": self.answer(kw)}


def fake_guide(folder, log):
    """Una Guide con la forma de la de verdad, pero con redes que se calculan a mano."""
    opened = []
    shapes = {}
    for a in (128, 256, 512):
        shapes["vector_context_encoder" + ("" if a == 512 else "_%d" % a)] = {
            "span_context_phone_ids": ((1, a), np.int32), "span_context_segment_ids": ((1, a), np.int32), "span_context_mask": ((1, a), np.bool_)}
    for n in guide.BOXES:
        shapes["vector_estimator_%d" % n] = {
            "noise": ((1, 24, n), np.float32), "time": ((1,), np.float32), "expanded_phone_ids": ((1, n), np.int32), "expanded_boundary_event_ids": ((1, n), np.int32),
            "expanded_modifier_event_ids": ((1, n), np.int32), "expanded_phone_phase": ((1, n), np.float32), "expanded_phone_log_duration": ((1, n), np.float32),
            "expanded_sentence_type_ids": ((1, n), np.int32), "voice_id": ((1,), np.int32), "language_id": ((1,), np.int32), "delivery_values": ((1, 5), np.float32),
            "delivery_present": ((1, 5), np.bool_), "latent_mask": ((1, n), np.float32), "span_context_hidden": ((1, 4), np.float32),
            "prefix_latents": ((1, 24, 96), np.float32), "prefix_mask": ((1, 96), np.bool_), "expanded_melody": ((1, n, 3), np.float32), "delivery_mode_id": ((1,), np.int32)}
        shapes["vocoder_%d" % n] = {"latents": ((1, 24, n), np.float32), "latent_mask": ((1, n), np.float32), "voice_id": ((1,), np.int32), "language_id": ((1,), np.int32), "emotion_id": ((1,), np.int32)}

    def answer(name):
        if "encoder" in name:
            return lambda kw: np.zeros((1, 4), np.float32)
        if "vocoder" in name:
            return lambda kw: np.repeat(kw["latents"][0, 0], guide.HOP)[None]
        return lambda kw: np.ones_like(kw["noise"])

    class Interpreter:
        def __init__(self, **kw):
            opened.append(kw)

        def get_signature_runner(self, name):
            return FakeRunner({k: {"shape": s, "dtype": d} for k, (s, d) in shapes[name].items()}, answer(name), log.setdefault(name, []))

    phones = [guide.SIL, "ˈ"] + sorted(set(guide.LENGTH) | set("aeiou"))
    files = {"manifest.json": {"controls": {"graph_input_contract": guide.CONTRACT, "delivery_modes": {"ids": {"spoken": 0, "sung": 1, "rap": 2}, "singing": {"voice_midi_center": {}}}},
                               "components": {n: {"artifacts": {"litert": {"path": "litert/%s.tflite" % n.split("_1")[0].split("_2")[0], "signature": n}}, "inputs": list(s)} for n, s in shapes.items()}},
             "assets/phone_vocab.json": {"token_to_id": {p: i + 3 for i, p in enumerate(phones)}}, "assets/voices.json": [{"id": "ariadne", "index": 5}], "assets/languages.json": [{"id": "es", "index": 2}]}
    for n, v in files.items():
        path = os.path.join(folder, *n.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as f:
            json.dump(v, f)
    os.makedirs(os.path.join(folder, "litert"), exist_ok=True)
    module = types.ModuleType("ai_edge_litert.interpreter")
    module.Interpreter = Interpreter
    with mock.patch.dict(sys.modules, {"ai_edge_litert": types.ModuleType("ai_edge_litert"), "ai_edge_litert.interpreter": module}):
        return guide.Guide(folder, 1), opened


class NetTest(unittest.TestCase):
    """Lo que recibe la red, trama a trama."""

    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.log = {}
        self.guide, self.opened = fake_guide(self.dir.name, self.log)

    def test_entradas_de_la_red(self):
        s = verse(.4)
        p = guide.plan(s)
        n = sum(p["size"])
        x = self.guide.latents(p, seed=3, mode="rap")
        self.assertEqual(x.shape, (24, n))
        box = next(b for b in guide.BOXES if b >= n)
        calls = self.log["vector_estimator_%d" % box]
        self.assertEqual([float(c["time"][0]) for c in calls], [0, .25, .5, .75])
        kw = calls[0]
        ids = [self.guide.phones[t] for t in p["tokens"]]
        self.assertEqual(kw["expanded_phone_ids"][0, :n].tolist(), np.repeat(ids, p["size"]).tolist())
        self.assertEqual(int(kw["latent_mask"].sum()), n)
        self.assertEqual((int(kw["voice_id"][0]), int(kw["language_id"][0]), int(kw["delivery_mode_id"][0])), (5, 2, 2))
        first = np.cumsum([0] + p["size"])
        accent = kw["expanded_modifier_event_ids"][0]
        for k, t in enumerate(p["tokens"]):
            if t in guide.VOWELS:
                self.assertEqual(bool(accent[first[k]]), p["tokens"][k - 1] == "ˈ")
        edges = np.flatnonzero(np.diff((kw["expanded_boundary_event_ids"][0] > 0).astype(int)) == 1) + 1
        self.assertEqual(edges.tolist(), [first[i] for i in p["words"]])  # cada palabra empieza en su primer sonido
        np.testing.assert_allclose(x[:, :n], calls[0]["noise"][0, :, :n] + 1, atol=1e-5)  # cuatro pasos de un cuarto

    def test_misma_semilla_mismo_ruido(self):
        p = guide.plan(verse(.4))
        a, b, c = self.guide.latents(p, seed=1), self.guide.latents(p, seed=1), self.guide.latents(p, seed=2)
        np.testing.assert_array_equal(a, b)
        self.assertGreater(np.abs(a - c).max(), .5)

    def test_onda_por_ventanas_sin_cortes(self):
        for n in (100, 767, 768, 2000):
            x = np.tile(np.arange(n, dtype=np.float32), (24, 1))
            np.testing.assert_array_equal(self.guide.wave(x), np.repeat(np.arange(n, dtype=np.float32), guide.HOP))

    def test_silencio_fuera_de_la_letra(self):
        s = verse(.4)
        with mock.patch.object(self.guide, "wave", side_effect=lambda x, v: np.ones(x.shape[1] * guide.HOP, np.float32)):
            y, t0 = self.guide.sing(s)
        t = np.arange(len(y)) / guide.SR + t0
        first = guide.timing(s)[0][1]
        self.assertTrue((y[t < first - .05] == 0).all())
        self.assertTrue((y[t > s[-1]["notes"][-1][1] + .26] == 0).all())
        self.assertTrue((y[(t > first) & (t < s[-1]["notes"][-1][1])] == 1).all())

    @mock.patch.object(guide, "TAKES", 1)  # las vocales de mentira no se parecen a ninguna: aquí se mira una toma
    def test_canta_ya_arreglado(self):
        s = [syllable("m a", 1.0, 1.2), syllable("n o", 2.2, .6)]
        turns = []

        def wave(x, voice):
            turns.append(1)
            return np.repeat(x[0], guide.HOP) * np.sin(2 * np.pi * 1000 * np.arange(x.shape[1] * guide.HOP) / guide.SR)

        def latents(p, voice, mode, seed):
            x = np.ones((24, sum(p["size"])), np.float32)
            k = round((1.6 - p["t0"]) / guide.FRAME)
            x[:, k: k + 6] = .02
            return x

        self.guide.wave, self.guide.latents = wave, latents
        y, t0 = self.guide.sing(s)
        part = y[int((1.1 - t0) * guide.SR): int((2.1 - t0) * guide.SR)]
        self.assertGreater(min(np.abs(b).max() for b in np.array_split(part, 40)), .9)
        self.assertEqual(len(turns), 2)  # y sin repetir de más

    def test_si_suena_otra_vocal_se_queda_con_la_mejor_toma(self):
        def sing(bad, voice=guide.VOICE):
            """Lo que canta si en las tomas suena otra vocal esos segundos: (cuál se queda, las semillas de todas)."""
            seeds = []

            def take(syllables, voice, mode, seed):
                seeds.append(seed)
                return len(seeds) - 1, 1.0, []

            with mock.patch.object(self.guide, "_take", take), mock.patch.object(guide, "odd", side_effect=bad):
                return self.guide.sing(verse(.4), voice, seed=9)[0], seeds

        self.assertEqual(sing([.05]), (0, [9]))                  # si está bien, ni se repite ni cambia
        self.assertEqual(sing([.5, .02])[0], 1)
        kept, seeds = sing([.5, .3, .2, .4])
        self.assertEqual((kept, len(seeds), len(set(seeds))), (2, guide.TAKES, guide.TAKES))
        self.assertEqual(sing([.5], "otra"), (0, [9]))           # de las demás voces no se sabe cómo suena cada vocal

    def test_un_archivo_que_no_se_abre_se_dice_y_se_vuelve_a_mirar(self):
        """Dañado, pero con el tamaño y la fecha de siempre: «sing-check» lo daba por bueno y no había forma de arreglarlo."""
        note = os.path.join(self.dir.name, guide.CHECKED)
        for step, error in ((lambda: self.guide.run("vocoder_768"), ValueError("Model provided has model identifier '....', should be 'TFL3'")),
                            (lambda: self.guide._json("manifest.json"), None)):
            with open(note, "w") as f:
                f.write("{}")
            if error is None:
                with open(os.path.join(self.dir.name, "manifest.json"), "w") as f:
                    f.write("{")
            with mock.patch.object(self.guide, "_interpreter", side_effect=error), self.assertRaisesRegex(UserError, "La voz guía está dañada. Vuelve a descargarla."):
                step()
            self.assertFalse(os.path.exists(note))
        with mock.patch.object(self.guide, "_interpreter", side_effect=MemoryError()), self.assertRaises(MemoryError):
            self.guide.run("vocoder_768")

    def test_errores_claros(self):
        s = verse(.4)
        s[0]["phones"][0] = "q"
        with self.assertRaisesRegex(ValueError, "no sabe pronunciar «q»"):
            self.guide.latents(guide.plan(s))
        with self.assertRaisesRegex(ValueError, "demasiado larga"):
            self.guide.latents(guide.plan(verse(1.4) + [dict(x, word=x["word"] + 5) for x in verse(1.4, 14)]))

    def test_rutas_con_tildes_se_dan_ya_leidas(self):
        folder = os.path.join(self.dir.name, "Canción de Íñigo")
        other, opened = fake_guide(folder, {})
        with open(os.path.join(folder, "litert", "vocoder.tflite"), "wb") as f:
            f.write(b"red")
        other._open("litert/vocoder.tflite")
        self.assertEqual(opened[-1]["model_content"], b"red")
        self.guide._open("litert/vocoder.tflite")
        self.assertIn("model_path", self.opened[-1])


@unittest.skipUnless(HAS_GUIDE, "falta la voz guía (SURGE_GUIDE_DIR)")
class RealGuideTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.guide = guide.Guide(GUIDE, 2)

    def test_canta_las_notas_a_su_hora(self):
        s = verse(.5)
        y, t0 = self.guide.sing(s, seed=1)
        self.assertGreater(np.abs(y).max(), .02)
        self.assertLess(np.abs(y).max(), 1.0)
        errors = []
        for x in s:
            (a, b, midi), = x["notes"]
            k = int((a + .3 * (b - a) - t0) * guide.SR)
            z = y[k: k + 2400].astype(float)
            hz = 440 * 2 ** ((midi - 69) / 12)
            lags = np.arange(int(guide.SR / hz / 1.3), int(guide.SR / hz * 1.3))
            r = [np.dot(z[:1200], z[q: q + 1200]) / np.sqrt(np.dot(z[:1200], z[:1200]) * np.dot(z[q: q + 1200], z[q: q + 1200]) + 1e-12) for q in lags]
            errors.append(1200 * np.log2(guide.SR / lags[int(np.argmax(r))] / hz))
        self.assertLess(np.median(np.abs(errors)), 60)

    def test_en_vuelve_no_se_queda_en_la_u(self):
        """Con estas semillas, la primera toma de «Vuelve sin hablar» dice «vuuuelve» o «hablaaeo»."""
        s, t = [], 1.0
        for p, core, word, d in (("b w e l", 2, 0, .9), ("b e", 1, 0, .45), ("s i n", 1, 1, .45), ("a", 0, 2, .45), ("b l a", 2, 2, .9)):
            s.append({"text": "", "word": word, "phones": p.split(), "core": core, "stress": d > .5, "notes": [[t, t + d, 60.5]]})
            t += d
        first, kept = [], []
        for seed in (4, 6, 8, 9, 11):
            y, t0, pieces = self.guide._take(s, guide.VOICE, "sung", seed)
            first.append(guide.odd(y, pieces, t0))
            kept.append(guide.odd(self.guide.sing(s, seed=seed)[0], pieces, t0))
        self.assertGreater(max(first), .2, first)
        self.assertLess(max(kept), guide.ODD + .03, kept)

    def test_la_toma_depende_solo_de_la_semilla(self):
        s = verse(.3)[:4]
        a, b, c = (self.guide.sing(s, seed=k)[0] for k in (1, 1, 2))
        np.testing.assert_array_equal(a, b)
        self.assertGreater(np.abs(a - c).max(), .01)


if __name__ == "__main__":
    unittest.main()
