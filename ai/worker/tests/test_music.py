"""El motor de musica: que archivos usa, como se le pide y que hace con lo que devuelve.

Las redes de verdad pesan 6 GB: aqui se usan unas diminutas con las mismas piezas y sin entrenar, que hacen ruido pero pasan por todo el
recorrido (peticion, base, partitura, pasos, sonido y archivo) en segundos. Lo que necesita PyTorch y diffusers se salta si no estan."""
import contextlib
import hashlib
import http.server
import io
import json
import os
import re
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

WORKER = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, WORKER)

import voice_worker  # noqa: E402
from surge_music import commands, engine, planner, rhythm, verses, weights  # noqa: E402

try:
    import diffusers  # noqa: F401
    import numpy as np
    import torch
    import transformers  # noqa: F401
except ImportError:
    torch = None


def run(order, req):
    """Los eventos de una orden, como los lee el programa."""
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        commands.COMMANDS[order](voice_worker, req)
    return [json.loads(x) for x in out.getvalue().splitlines()]


class WeightsTest(unittest.TestCase):
    def test_every_file_is_pinned(self):
        """Direccion fija a una revision, tamano y huella: si cambian el archivo en su pagina, no se instala."""
        seen = set()
        for name in weights.MODELS:
            for rel, (url, size, sha) in weights.files(name).items():
                self.assertRegex(url, r"^https://huggingface\.co/ACE-Music/[\w.-]+/resolve/[0-9a-f]{40}/")
                self.assertRegex(sha, r"^[0-9a-f]{64}$")
                self.assertGreater(size, 1000000, rel)
                self.assertNotIn("..", rel)
                seen.add(sha)
        self.assertEqual(len(seen), 12)
        self.assertAlmostEqual(weights.megabytes("normal"), 6332, delta=1)
        self.assertRaises(ValueError, weights.files, "otra")

    def test_only_checked_files_count(self):
        with tempfile.TemporaryDirectory() as t, mock.patch.dict(weights.MODELS, {"planner": {"a/b.bin": ("https://x", 4, hashlib.sha256(b"hola").hexdigest())}}):
            self.assertEqual(weights.missing(t, "planner"), ["a/b.bin"])
            os.makedirs(os.path.join(t, "a"))
            path = os.path.join(t, "a", "b.bin")
            with open(path, "wb") as f:
                f.write(b"hol")
            self.assertEqual(weights.missing(t, "planner"), ["a/b.bin"])  # cortado
            with open(path, "wb") as f:
                f.write(b"hola")
            self.assertEqual(weights.missing(t, "planner"), [])
            self.assertEqual(weights.unverified(t, "planner"), ["a/b.bin"])  # esta entero, pero nadie ha mirado que sea el
            weights.mark(t, "a/b.bin")
            self.assertEqual(weights.unverified(t, "planner"), [])
            os.utime(path, (1, 1))
            self.assertEqual(weights.unverified(t, "planner"), ["a/b.bin"])  # lo han tocado despues


class Site(http.server.BaseHTTPRequestHandler):
    """La pagina de los autores, en pequeno. Corta la primera descarga a la mitad."""
    data, cut, asked = b"", 0, []

    def do_GET(self):
        body, start = Site.data, 0
        got = re.match(r"bytes=(\d+)-", self.headers.get("Range") or "")
        if got:
            start = int(got[1])
        Site.asked.append(start)
        self.send_response(206 if got else 200)
        if got:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, len(body) - 1, len(body)))
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(body) - start))
        self.end_headers()
        end = len(body)
        if Site.cut:
            end, Site.cut = Site.cut, 0
        self.wfile.write(body[start:end])

    def log_message(self, *a):
        pass


class GetTest(unittest.TestCase):
    def setUp(self):
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        Site.data, Site.cut, Site.asked = os.urandom(900000), 0, []
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def files(self, sha=None):
        url = "http://127.0.0.1:%d/peso" % self.server.server_port
        return mock.patch.dict(weights.MODELS, {"planner": {"planner/peso.bin": (url, len(Site.data), sha or hashlib.sha256(Site.data).hexdigest())}})

    def test_goes_on_where_it_stopped(self):
        Site.cut = 400000
        with self.files(), mock.patch("time.sleep"):
            events = run("get", {"folder": self.dir.name, "model": "planner"})
        self.assertEqual(events[-1]["event"], "result")
        self.assertEqual(Site.asked, [0, 400000])
        with open(os.path.join(self.dir.name, "planner", "peso.bin"), "rb") as f:
            self.assertEqual(f.read(), Site.data)
        with self.files():
            self.assertEqual(weights.unverified(self.dir.name, "planner"), [])
            Site.asked.clear()
            run("get", {"folder": self.dir.name, "model": "planner"})
        self.assertEqual(Site.asked, [])  # ya esta y comprobado: no se vuelve a bajar

    def test_refuses_another_file(self):
        with self.files(sha="0" * 64), mock.patch("time.sleep"):
            with self.assertRaisesRegex(ValueError, "IA de música.*no es lo oficial"):
                run("get", {"folder": self.dir.name, "model": "planner"})
        self.assertFalse(os.path.exists(os.path.join(self.dir.name, "planner", "peso.bin")))

    def test_says_when_it_does_not_fit(self):
        with self.files(), mock.patch("shutil.disk_usage", return_value=mock.Mock(free=1000)):
            with self.assertRaisesRegex(ValueError, "No cabe"):
                run("get", {"folder": self.dir.name, "model": "planner"})
        self.assertEqual(Site.asked, [])


class AskTest(unittest.TestCase):
    def test_words(self):
        self.assertEqual(engine.asked("Haz esto:", "Dark trap", 34.3, 140, "G# minor", "4"),
                         "# Instruction\nHaz esto:\n\n# Caption\nDark trap\n\n# Metas\n- bpm: 140\n- timesignature: 4\n- keyscale: G# minor\n- duration: 34 seconds\n<|endoftext|>\n")
        self.assertIn("- bpm: N/A\n- timesignature: N/A\n- keyscale: N/A\n", engine.asked("x", "y", 10))
        self.assertIn("[Instrumental]<|endoftext|>", engine.sung(""))
        self.assertEqual(engine.sung("[Verse]\nHola", "es"), "# Languages\nes\n\n# Lyric\n[Verse]\nHola<|endoftext|>")

    def test_same_words_as_the_official_program(self):
        if torch is None:
            self.skipTest("sin diffusers")
        from diffusers import AceStepPipeline

        pipe = AceStepPipeline.__new__(AceStepPipeline)
        for facts in (("Dark trap", 34.3, 140, "G# minor", "4"), ("Vals", 22.8, 126, "D minor", "3")):
            text, words = pipe._format_prompt(facts[0], "[Intro]", "unknown", facts[1], engine.ORDER["make"], *facts[2:])
            self.assertEqual(engine.asked(engine.ORDER["make"], *facts), text)
            self.assertEqual(engine.sung("[Intro]"), words)
            self.assertEqual(engine.sung("[Verse]\nCuento las luces", "es"), pipe._format_prompt("x", "[Verse]\nCuento las luces", "es", 30)[1])

    def test_script(self):
        t = planner.script("Dark trap", "[Intro]", 30, 140, "A minor", "4")
        self.assertTrue(t.startswith("<|im_start|>system\n# Instruction\nGenerate audio semantic tokens"))
        self.assertTrue(t.endswith("<think>\nbpm: 140\ncaption: Dark trap\nduration: 30\nkeyscale: A minor\nlanguage: unknown\ntimesignature: 4\n</think>\n\n"))
        self.assertNotIn("bpm", planner.script("x", "", 30))
        self.assertIn("\nlanguage: es\n", planner.script("Trap", "[Verse]\nHola", 30, language="es"))
        self.assertIn("# Lyric\n[Verse]\nHola\n<|im_end|>", planner.script("Trap", "[Verse]\nHola", 30, language="es"))
        # La peticion vacia no lleva ni descripcion ni letra ni datos: por eso exagerar la diferencia tambien exagera la letra.
        self.assertTrue(planner.NOTHING.endswith("<|im_start|>user\nNO USER INPUT<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n"))

    def test_long_facts_fold_like_yaml(self):
        """Los datos van escritos como los escribe YAML, que es como los vio al aprender."""
        try:
            import yaml
        except ImportError:
            self.skipTest("sin PyYAML")
        for text in ("Trap", "Dark modern trap song, male vocal singing in Spanish, melodic rap, clear upfront lead voice, glass bell melody, deep booming 808 bass, hard drums " * 2):
            self.assertEqual(planner.fold("caption", text.strip()), yaml.dump({"caption": text.strip()}, allow_unicode=True).strip())

    def test_steps(self):
        whole = engine.steps_from(1)
        self.assertEqual(len(whole), 8)
        self.assertEqual(whole[0], 1)
        for strength in (0.4, 0.65, 0.8, 0.92):
            s = engine.steps_from(strength)
            self.assertAlmostEqual(s[0], strength)
            self.assertTrue(all(a - b > 0.03 for a, b in zip(s, s[1:])), s)
        self.assertGreater(len(engine.steps_from(0.92)), len(engine.steps_from(0.65)))

    def test_the_official_correction(self):
        """Lo que cambia despacio se aleja de lo limpio al principio; el detalle, al final. En medio de nada, no hace nada."""
        if torch is None:
            self.skipTest("sin PyTorch")
        clean = torch.randn(1, 7, 64, generator=torch.Generator().manual_seed(1))
        self.assertLess(float((engine.correct(clean, clean, 0.5) - clean).abs().max()), 1e-6)
        slow, quick = torch.full((1, 8, 64), 0.4), 0.4 * torch.tensor([1.0, -1.0]).repeat(4).view(1, 8, 1).expand(1, 8, 64)
        clean = torch.randn(1, 8, 64, generator=torch.Generator().manual_seed(2))
        for t in (1.0, 0.75, 0.3):
            self.assertLess(float((engine.correct(clean + slow, clean, t) - clean - slow * (1 + engine.LOW * t)).abs().max()), 1e-5)
            self.assertLess(float((engine.correct(clean + quick, clean, t) - clean - quick * (1 + engine.HIGH * (1 - t))).abs().max()), 1e-5)

    def test_windows(self):
        """Los trozos cubren todo sin repetir ni saltarse nada, y ninguno pide mas memoria de la cuenta."""
        for n in (1, 100, 232, 233, 256, 300, 857, 3750, 15000):
            w = list(engine.windows(n))
            self.assertEqual([w[0][0], w[-1][1]], [0, n])
            self.assertTrue(all(a[1] == b[0] for a, b in zip(w, w[1:])))
            for a, b, lo, hi in w:
                self.assertLess(a, b)
                self.assertLessEqual(hi - lo, engine.WINDOW + engine.EDGE)
                self.assertTrue(lo == 0 or a - lo == engine.EDGE)
                self.assertTrue(hi == n or hi - b == engine.EDGE)

    def test_names(self):
        self.assertEqual(engine.rename("layers.3.self_attn.k_norm.weight"), "layers.3.self_attn.norm_k.weight")
        self.assertEqual(engine.rename("layers.3.cross_attn.o_proj.weight"), "layers.3.cross_attn.to_out.0.weight")
        self.assertEqual(engine.rename("proj_in.1.bias"), "proj_in_conv.bias")
        self.assertEqual(engine.rename("time_embed.linear_1.weight"), "time_embed.linear_1.weight")


@unittest.skipIf(torch is None, "sin NumPy")
class VersesTest(unittest.TestCase):
    """Donde cae cada verso, con una atencion inventada: cada ficha mira su sitio y hay rayas y ruido por encima."""

    class Tok:
        def decode(self, ids, skip_special_tokens=False):
            return "".join(chr(i) for i in ids)

    def attention(self, text, places, columns, seed=1):
        r = np.random.RandomState(seed)
        w = r.uniform(0, 0.02, (7, len(text), columns))
        w[:, :, 5] += 0.2  # un momento que miran todas
        w[:, 3] += 0.05  # una ficha que mira todo
        for i, at in places.items():
            w[:, i, at:at + 3] += 0.8
        return w

    def test_each_verse_in_its_place(self):
        text = "[Verse]\nhola que tal\nadios amor\n\n[Chorus]\nsube y baja"
        at, places = {"hola": 30, "adios": 90, "sube": 160}, {}
        for word, line in (("hola", "hola que tal"), ("adios", "adios amor"), ("sube", "sube y baja")):
            for k in range(len(line)):
                places[text.index(line) + k] = at[word] + 3 * k
        out = verses.where(self.attention(text, places, 260), [ord(c) for c in text], self.Tok())
        self.assertEqual([v["text"] for v in out], ["hola que tal", "adios amor", "sube y baja"])
        for v, start in zip(out, at.values()):
            self.assertAlmostEqual(v["from"], start * verses.STEP, delta=0.5)
            self.assertGreater(v["seen"], 0.5)

    def test_a_missing_verse_is_not_seen(self):
        text = "hola que tal\nadios amor\nsube y baja"
        places = {i: 20 + 3 * i for i in range(12)}
        places.update({text.index("sube") + k: 150 + 3 * k for k in range(11)})
        out = verses.where(self.attention(text, places, 260), [ord(c) for c in text], self.Tok())
        self.assertLess(out[1]["seen"], 0.4 * min(out[0]["seen"], out[2]["seen"]))
        self.assertEqual(verses.where(self.attention("[Intro]", {}, 40), [ord(c) for c in "[Intro]"], self.Tok()), [])


@unittest.skipIf(torch is None, "sin PyTorch")
class RhythmTest(unittest.TestCase):
    """Poner lo que compone la IA al tempo pedido y con cada parte en su sitio. Sin la red: se inventan los numeros que ella daria, al reves que se leen."""

    FORM = [(0, 4), (1, 8), (3, 8), (5, 4)]
    BEAT = {0: (1.0, 0.1, 0.1, 0.4), 4: (0.1, 0.8, 1.0, 0.8), 8: (0.2, 0.1, 0.1, 0.4), 10: (0.9, 0.1, 0.1, 0.2), 12: (0.1, 0.8, 1.0, 0.8), 14: (0.1, 0.1, 0.1, 0.5)}

    def played(self, bpm, bars, one=0.0, loud=(), empty=(), beat=None, seed=1):
        """Los numeros de una pieza con ese dibujo de bateria. empty: compases sin bateria; loud: los que suenan mas. El 'uno' cae en el segundo 'one'."""
        bar = 240 / bpm
        n = int(round((bars * bar + one) * 25))
        hits, sound = np.zeros((n * 4, 4)), np.zeros((n, 4))
        for k in range(-1, bars):
            for i, zones in (beat or self.BEAT).items():
                at = int(round((one + (k + i / 16) * bar) * 100))
                if k not in empty and 0 <= at < len(hits):
                    hits[at] = zones
            a, b = (int(round(max(0, one + x * bar) * 25)) for x in (k, k + 1))
            sound[a:b] = -45 if k in empty else (-8, -12, -14, -14) if k in loud else (-14, -18, -20, -20)
        # De lo que se quiere leer a los numeros que lo dan: la misma cuenta del reves, por minimos cuadrados.
        still = np.zeros((n, 64), np.float32)
        got = [rhythm._read(still, what).reshape(n, -1) for what in ("hits", "levels")]
        want = np.concatenate([(hits.reshape(n, 16) - got[0]) * 20, sound - got[1]], 1)
        table = np.concatenate([rhythm._table["hits"][0][:576] * 20, rhythm._table["levels"][0][:576]], 1).reshape(9, 64, 20)
        there = lambda z: sum(np.pad(z, ((4, 4), (0, 0)))[j:j + n] @ table[j] for j in range(9))
        back = lambda r: sum(np.pad(r, ((4, 4), (0, 0)))[8 - j:8 - j + n] @ table[j].T for j in range(9))
        z, r = np.zeros((n, 64)), back(want)
        p, size = r, (r ** 2).sum()
        for _ in range(25):
            q = back(there(p)) + p
            step = size / (p * q).sum()
            z, r, old = z + step * p, r - step * q, size
            size = (r ** 2).sum()
            p = r + size / old * p
        return (z + np.random.RandomState(seed).normal(0, 0.02, z.shape)).astype(np.float32)

    def test_reads_the_tempo(self):
        for bpm, asked in ((90.0, 92), (92.3, 92), (87.4, 97), (139.2, 140), (150.0, 140), (133.0, 133)):
            got, clear = rhythm.tempo(self.played(bpm, 24, 0.3), asked)
            self.assertAlmostEqual(got, bpm, delta=0.05)
            self.assertGreater(clear, rhythm.CLEAR)
        self.assertLess(rhythm.tempo(np.random.RandomState(1).normal(0, 1, (1500, 64)), 92)[1], rhythm.CLEAR)  # sin pulso no se fia
        self.assertEqual(rhythm.tempo(self.played(92, 1), 92)[1], 0)  # ni con un compas: no da para distinguirlo de otro
        self.assertIsNone(rhythm.Fit(92, 4, self.FORM)(0, self.played(90, 2), torch.zeros(1, 133, 64)))

    def test_finds_where_the_bar_starts(self):
        rate, bar = 48000, 240 / 120
        mix = np.zeros(int(8 * bar * rate), np.float32)
        noise = np.random.RandomState(3).normal(0, 1, rate // 20).astype(np.float32) * np.linspace(1, 0, rate // 20) ** 3
        kick = np.sin(2 * np.pi * 60 * np.arange(rate // 8) / rate).astype(np.float32) * np.linspace(1, 0, rate // 8) ** 2
        for k in range(8):
            for i, x in ((0, kick), (10, kick), (4, noise), (12, noise)):
                at = int((k + i / 16) * bar * rate)
                mix[at:at + len(x)] += x[:len(mix) - at]
        pattern = rhythm.groove(mix, rate, 120)
        self.assertEqual(pattern.shape, (16, 4))
        self.assertEqual({int(i) for i in np.argsort(-pattern[:, 0])[:2]}, {0, 10})
        self.assertEqual({int(i) for i in np.argsort(-pattern[:, 3])[:2]}, {4, 12})
        beat = {0: (1, 0, 0, 0.1), 10: (1, 0, 0, 0.1), 4: (0, 1, 1, 1), 12: (0, 1, 1, 1)}
        for one in (0.0, 0.26, -0.21, 0.5):
            self.assertAlmostEqual(rhythm.first(self.played(118.0, 24, one, beat=beat), 118.0, 4, pattern), one, delta=0.03)
        self.assertEqual(rhythm.first(self.played(118.0, 24, 0.3), 118.0), 0.0)  # sin con que comparar, el principio

    def test_reads_each_bar(self):
        z = self.played(92, 20, 0.2, loud=range(10, 14), empty=[0, 1, 2, 3, 18, 19])
        level, highs = rhythm.bars(z, 92, 4, 0.2)
        self.assertEqual(len(level), 20)
        self.assertGreater(highs[4:18].min(), highs[[0, 1, 2, 3, 18, 19]].max() + 10)
        self.assertGreater(level[10:14].min(), level[[4, 5, 6, 7, 8, 9, 14, 15, 16]].max() + 2)

    def test_every_part_in_its_place(self):
        """Seis compases de entrada, base, un estribillo mas fuerte y tres para acabar: sale la forma pedida, y no la suya."""
        level = np.array([-30.0] * 6 + [-12] * 12 + [-7] * 8 + [-12] * 6 + [-28] * 3)
        highs = np.array([-60.0] * 6 + [-20] * 12 + [-16] * 8 + [-20] * 6 + [-60] * 3)
        order = rhythm.arrange(level, highs, [(0, 4), (3, 8), (1, 12), (3, 12), (5, 4)])
        self.assertEqual(len(order), 40)
        self.assertEqual(order[:4], [2, 3, 4, 5])  # lo de justo antes de que entre la base
        self.assertEqual(order[4:12], list(range(18, 26)))
        self.assertEqual(order[24:32], order[4:12])  # el estribillo es siempre el mismo
        self.assertEqual(order[12:24], list(range(6, 18)))
        self.assertEqual(order[-4:], [31, 32, 33, 34])
        for form in ([(1, 16)], [(0, 2), (2, 4), (3, 16), (4, 8), (1, 24), (5, 6)], [(4, 4), (0, 12), (5, 50)]):
            order = rhythm.arrange(level, highs, form)
            self.assertEqual(len(order), sum(n for _, n in form))
            self.assertTrue(all(0 <= k < 35 for k in order))
        self.assertEqual(rhythm.arrange(level[3:], highs[3:], [(0, 4), (3, 8)])[:4], [2, 0, 1, 2])  # con poca entrada se repite, pero acaba donde debe
        self.assertIsNone(rhythm.arrange(level[:6], highs[:6], [(0, 4), (3, 8)]))  # sin base no hay de donde sacarla
        flat = rhythm.arrange(np.full(30, -10.0), np.full(30, -20.0), [(0, 4), (1, 8), (3, 8), (5, 4)])  # base de principio a fin
        self.assertEqual((len(flat), flat[-4:]), (24, [26, 27, 28, 29]))

    def test_without_a_form_both_ends_stay(self):
        self.assertEqual(rhythm.same(20, 20), list(range(20)))
        more, less = rhythm.same(20, 23), rhythm.same(20, 17)
        self.assertEqual((len(more), more[:16], more[-4:]), (23, list(range(16)), [16, 17, 18, 19]))
        self.assertEqual(less, list(range(13)) + [16, 17, 18, 19])
        self.assertEqual([len(rhythm.same(n, m)) for n, m in ((1, 3), (3, 2), (9, 40), (50, 4))], [1, 2, 40, 4])

    def test_reads_the_score_at_another_pace(self):
        """Cada numero de la partitura dice de que momento salio: se ve si el compas 5 de la cancion es de verdad el 12 de la escrita."""
        score = torch.arange(2500, dtype=torch.float32).view(1, -1, 1).expand(1, 2500, 64) / 25  # segundos
        order = [3, 12, 12, 0, 20]
        got = rhythm.reread(score, order, 90, 92, 4, 0.25)[0, :, 0].numpy()
        old, new = 240 / 90, 240 / 92
        self.assertEqual(len(got), round(5 * new * 25))
        for i, k in enumerate(order):
            for part in (0.1, 0.5, 0.9):
                t = (i + part) * new
                self.assertAlmostEqual(got[int(t * 25)], 0.25 + (k + (int(t * 25) / 25 - i * new) / new) * old, delta=0.002)
        self.assertTrue(torch.equal(rhythm.reread(score, range(10), 92, 92), score[:, :round(10 * new * 25)]))
        early = rhythm.reread(score, [0, 36, 60], 90, 92, 4, -0.3)  # ni antes del principio ni despues del final
        self.assertTrue(0 <= float(early.min()) and float(early.max()) <= 99.96)

    def test_puts_a_song_in_shape(self):
        """De punta a punta: escrita a 90, con seis compases de entrada y sin final, y se pide a 92 con cuatro y un final."""
        z = self.played(90, 36, 0.2, loud=range(18, 26), empty=[0, 1, 2, 3, 4, 5, 33, 34, 35])
        score = torch.arange(len(z), dtype=torch.float32).view(1, -1, 1).expand(1, len(z), 64) / 25
        fit = rhythm.Fit(92, 4, self.FORM)
        with mock.patch.object(rhythm, "first", return_value=0.2):
            new, fresh = fit(0, z, score)
        self.assertEqual(fresh, 0)
        self.assertEqual(new.shape, (1, round(24 * 240 / 92 * 25), 64))
        note = fit.notes[0]
        self.assertAlmostEqual(note["written"], 90, delta=0.05)
        self.assertTrue(note["again"] and note["form"])
        bar = lambda i: (float(new[0, int((i + 0.5) * 240 / 92 * 25), 0]) - 0.2) / (240 / 90)
        self.assertEqual([int(bar(i)) for i in (0, 3, 4, 11, 12, 19, 20, 23)], [2, 5, 6, 13, 18, 25, 32, 35])
        # La segunda vez solo se apunta como ha quedado.
        self.assertIsNone(fit(0, self.played(92, 24, 0, empty=[0, 1, 2, 3, 23]), new))
        self.assertAlmostEqual(fit.notes[0]["bpm"], 92, delta=0.05)
        # Sin forma, y ya a tempo, no se toca; y si no se oye el pulso, tampoco.
        self.assertIsNone(rhythm.Fit(92)(0, self.played(90, 24), score))  # un 2 %: lo cuadra el programa
        fit = rhythm.Fit(92, near=0)
        self.assertIsNone(fit(0, self.played(92, 24), score))
        self.assertIsNone(fit(1, np.random.RandomState(1).normal(0, 1, (1500, 64)), score))
        self.assertFalse(fit.notes[0]["again"] or fit.notes[1]["again"])
        self.assertIsNotNone(fit(2, self.played(90, 24), score))
        # 150 son dos codigos justos por pulso: antes de creerselo, prueba con otro ruido, y con otro mas. Si sigue, es que lo lleva escrito.
        fit = rhythm.Fit(140)
        self.assertEqual(fit(1, self.played(150, 24), score)[1], 1)
        self.assertEqual(fit(1, self.played(150, 24), score)[1], 2)
        new, fresh = fit(1, self.played(150, 24), score)
        self.assertEqual((fresh, fit.notes[1]["again"], fit.notes[1]["tries"]), (0, True, 2))
        self.assertEqual(fit(2, self.played(150, 24), score)[1], 1)
        self.assertIsNone(fit(2, self.played(140, 24), score))  # con el otro ruido va a lo pedido: sigue con ese
        self.assertIsNone(rhythm.Fit(150)(0, self.played(150, 24), score))  # y si es lo que se pidio, nada que probar


TINY = {"attention_bias": False, "attention_dropout": 0.0, "head_dim": 8, "hidden_size": 32, "intermediate_size": 48, "num_attention_heads": 4,
        "num_key_value_heads": 2, "rms_norm_eps": 1e-6, "rope_theta": 1000000, "sliding_window": 16}


@unittest.skipIf(torch is None, "sin PyTorch o sin diffusers")
class WholeTest(unittest.TestCase):
    """De la peticion al archivo, con redes diminutas guardadas igual que las oficiales."""

    @classmethod
    def setUpClass(cls):
        from diffusers import AceStepTransformer1DModel, AutoencoderOobleck
        from diffusers.pipelines.ace_step import modeling_ace_step as m
        from safetensors.torch import save_file
        from tokenizers import Tokenizer, models, pre_tokenizers
        from transformers import Qwen3Config, Qwen3Model

        cls.box = tempfile.TemporaryDirectory()
        cls.dir = cls.box.name
        e, p = engine, planner
        cls.patches = [
            mock.patch.object(e, "WORDS", dict(TINY, num_lyric_encoder_hidden_layers=1, num_timbre_encoder_hidden_layers=1, text_hidden_dim=32, timbre_hidden_dim=64)),
            mock.patch.object(e, "MUSIC", dict(e.MUSIC, **TINY, encoder_hidden_size=32, num_hidden_layers=2)),
            mock.patch.object(e, "TOKENS", dict(TINY, audio_acoustic_hidden_dim=64, num_attention_pooler_hidden_layers=1, pool_window_size=5)),
            mock.patch.object(e, "SOUND", dict(e.SOUND, channel_multiples=[1, 1, 1, 1, 1], decoder_channels=8)),
            mock.patch.object(e, "TEXT", dict(e.TEXT, hidden_size=32, intermediate_size=48, num_hidden_layers=1, num_attention_heads=4, num_key_value_heads=2, head_dim=8, vocab_size=300)),
            mock.patch.object(p, "CONFIG", dict(p.CONFIG, hidden_size=16, intermediate_size=16, num_hidden_layers=1, num_attention_heads=2, num_key_value_heads=1, head_dim=8,
                                                vocab_size=300 + p.CODES)),
            mock.patch.object(p, "FIRST", 300),
            mock.patch.object(e, "HEEDS", {0: (1,), 1: (2, 3)}),
            mock.patch.object(e, "WINDOW", 80), mock.patch.object(e, "SHORTEST", 2.0)]  # corto y, aun asi, en mas de un trozo
        for x in cls.patches:
            x.start()
        torch.manual_seed(1)

        def official(net, prefix):
            """Los nombres con los que publican los pesos, que no son los de la biblioteca."""
            back = [(b, a) for a, b in e.RENAMES]
            out = {}
            for k, v in net.state_dict().items():
                for a, b in back:
                    k = k.replace(a, b)
                out[prefix + k] = v.clone().to(torch.bfloat16)
            return out

        words = m.AceStepConditionEncoder(**e.WORDS)
        quantizer = m.AceStepAudioTokenizer(fsq_dim=32, fsq_input_levels=[8, 8, 8, 5, 5, 5], fsq_input_num_quantizers=1, **e.TOKENS)
        big = official(AceStepTransformer1DModel(**e.MUSIC), "decoder.")
        big.update({k: v for k, v in official(words, "encoder.").items() if "silence_latent" not in k and "null_condition" not in k})
        big.update(official(quantizer, "tokenizer."))
        big.update(official(m.AceStepAudioTokenDetokenizer(**e.TOKENS), "detokenizer."))
        for d in ("text", "planner"):
            os.makedirs(os.path.join(cls.dir, d))
        save_file(big, os.path.join(cls.dir, "normal.safetensors"))
        save_file(AutoencoderOobleck(**e.SOUND).state_dict(), os.path.join(cls.dir, "sound.safetensors"))
        save_file(Qwen3Model(Qwen3Config(rope_theta=1000000, **e.TEXT)).state_dict(), os.path.join(cls.dir, "text", "model.safetensors"))
        save_file(Qwen3Model(Qwen3Config(rope_theta=1000000, **p.CONFIG)).state_dict(), os.path.join(cls.dir, "planner", "model.safetensors"))
        torch.save(torch.randn(1, 64, 2000) * 0.1, os.path.join(cls.dir, "silence.pt"))
        vocab = {"[?]": 0, **{chr(c): c - 31 for c in range(32, 127)}, "\n": 100}
        for name, extra in (("text", {}), ("planner", {"<|audio_code_0|>": 300})):
            t = Tokenizer(models.WordLevel(dict(vocab, **extra), unk_token="[?]"))
            t.pre_tokenizer = pre_tokenizers.Split("", "isolated")
            t.save(os.path.join(cls.dir, name, "tokenizer.json"))
        rows = {n: {r: ("https://x", os.path.getsize(os.path.join(cls.dir, *r.split("/"))), "0" * 64) for r in rel} for n, rel in
                (("normal", ["normal.safetensors"]), ("planner", ["planner/model.safetensors", "planner/tokenizer.json"]))}
        common = {r: ("https://x", os.path.getsize(os.path.join(cls.dir, *r.split("/"))), "0" * 64) for r in weights.COMMON}
        for x in (mock.patch.dict(weights.MODELS, rows), mock.patch.object(weights, "COMMON", common)):
            x.start()
            cls.patches.append(x)
        for n in ("normal", "planner"):
            for r in weights.files(n):
                weights.mark(cls.dir, r)
        from surge_voice.audio_io import write_wav_float

        cls.base = os.path.join(cls.dir, "base.wav")
        time = np.arange(48000 * 3) / 48000
        cls.sound = np.stack([np.sin(2 * np.pi * 220 * time), np.sin(2 * np.pi * 330 * time)], 1).astype(np.float32) * 0.4
        write_wav_float(cls.base, cls.sound, 48000)

    @classmethod
    def tearDownClass(cls):
        for x in cls.patches:
            x.stop()
        cls.box.cleanup()

    def make(self, **more):
        req = dict({"folder": self.dir, "out": os.path.join(self.dir, "sale"), "seconds": 2.4, "bpm": 120, "key": "A minor", "meter": "4", "caption": "Trap", "tags": "[Intro]",
                    "seeds": [3], "device": "cpu", "threads": 2}, **more)
        events = run("make", req)
        self.assertEqual(events[-1]["event"], "result")
        values = [x["value"] for x in events[:-1]]
        self.assertEqual(values, sorted(values))  # la barra no va hacia atras
        self.assertGreater(len(values), 5)
        return events[-1], [self.read(f["path"]) for f in events[-1]["files"]]

    @staticmethod
    def read(path):
        from surge_voice.audio_io import read_wav

        x, rate = read_wav(path)
        assert rate == 48000
        return x

    def test_from_words(self):
        r, (a, b) = self.make(seeds=[3, 4])
        self.assertEqual([a.shape, b.shape], [(115200, 2)] * 2)  # justo lo que dura
        self.assertTrue(np.isfinite(a).all() and np.abs(a).max() <= 0.981)
        self.assertGreater(np.abs(a - b).mean(), 1e-5)  # otra semilla, otra version
        _, (again,) = self.make(seeds=[3])
        self.assertLess(np.abs(a - again).max(), 1e-4)  # y con la misma, la misma

    def test_over_a_base(self):
        _, (near,) = self.make(base={"path": self.base, "strength": 0.3})
        _, (far,) = self.make(base={"path": self.base, "strength": 0.9})
        _, (free,) = self.make()
        self.assertLess(np.abs(free - far).mean(), np.abs(free - near).mean())  # cuanto mas libre, menos queda de la base
        _, (score,) = self.make(base={"path": self.base, "strength": 0.9, "follow": True})
        self.assertGreater(np.abs(score - far).mean(), 1e-6)

    def test_only_the_shape(self):
        """Desde cero, con la partitura del esqueleto solo al principio: ni la copia entera ni va por libre, y despues ya no la oye."""
        shape = {"path": self.base, "strength": 1.0, "follow": True}
        asked, read = [], engine.Engine.read
        with mock.patch.object(engine.Engine, "read", lambda box, prompts, tags: asked.append(prompts) or read(box, prompts, tags)):
            _, (some,) = self.make(base=dict(shape, lead=4))
            _, (all_,) = self.make(base=shape)
        self.assertEqual([[p.split("\n")[1] for p in x] for x in asked], [[engine.ORDER["score"], engine.ORDER["make"]], [engine.ORDER["score"]]])
        _, (free,) = self.make()
        for a, b in ((some, all_), (some, free), (all_, free)):
            self.assertGreater(np.abs(a - b).mean(), 1e-6)
        _, (every,) = self.make(base=dict(shape, lead=8))  # en los ocho pasos es lo mismo que siempre
        self.assertLess(np.abs(every - all_).max(), 1e-4)
        # El audio de la base no llega a la red: solo su partitura.
        got = []

        def compose(texts, words, length, seeds, start, strength, part, old, like, scores, lead, told, fix=False):
            got.append((len(texts), start, len(scores), lead))
            for v in (0.2, 0.6, 1):
                told(v)
            return [torch.zeros(1, length, 64)]

        with mock.patch.object(engine.Engine, "compose", side_effect=compose):
            self.make(base=dict(shape, lead=4))
        self.assertEqual(got, [(2, None, 1, 4)])

    def test_the_correction_is_only_for_what_it_invents(self):
        """Tocar sobre una base sigue dando lo mismo que antes de la 1.17: la correccion solo se hace si se pide."""
        base = {"path": self.base, "strength": 0.8, "follow": True}
        with mock.patch.object(engine, "correct", side_effect=AssertionError("no se ha pedido")):
            _, (plain,) = self.make(base=base)
        _, (fixed,) = self.make(base=base, fix=True)
        self.assertGreater(np.abs(plain - fixed).mean(), 1e-6)

    def test_lazy_gives_the_same_numbers(self):
        """Los pesos a 16 bits y las cuentas a 32 dan lo mismo que cargarlo todo a 32."""
        a, b = engine.Engine(self.dir), engine.Engine(self.dir)
        b.light = False
        self.assertTrue(a.light and a.dtype == b.dtype == torch.float32)
        with torch.no_grad():
            x, c, k = torch.randn(1, 40, 64), torch.randn(1, 40, 128), torch.randn(1, 7, 32)
            y = [n._music_net()(hidden_states=x, timestep=torch.ones(1) * 0.9, timestep_r=torch.ones(1) * 0.9, encoder_hidden_states=k, context_latents=c, return_dict=False)[0] for n in (a, b)]
        self.assertTrue(torch.equal(*y))
        net = a._music_net()
        self.assertEqual({p.dtype for m in net.modules() if type(m) is torch.nn.Linear for p in m.parameters(recurse=False)}, {torch.bfloat16})

    def test_only_a_part(self):
        _, (x,) = self.make(part={"path": self.base, "from": 0.8, "to": 1.6})
        old = self.sound[:115200]
        self.assertTrue(np.array_equal(x[:33600], old[:33600]))  # hasta 0,7 s
        self.assertTrue(np.array_equal(x[81600:], old[81600:]))  # y desde 1,7
        self.assertGreater(np.abs(x[48000:67200] - old[48000:67200]).mean(), 0.05)
        # Con la base de SURGE delante, el trozo nuevo la sigue; lo de fuera tampoco se toca.
        from surge_voice.audio_io import write_wav_float

        low = os.path.join(self.dir, "grave.wav")
        write_wav_float(low, (self.sound * 0.1).astype(np.float32), 48000)
        _, (y,) = self.make(base={"path": low, "strength": 0.5, "follow": True}, part={"path": self.base, "from": 0.8, "to": 1.6})
        self.assertTrue(np.array_equal(y[:33600], old[:33600]) and np.array_equal(y[81600:], old[81600:]))
        self.assertGreater(np.abs(y[48000:67200] - x[48000:67200]).mean(), 1e-4)
        with self.assertRaisesRegex(ValueError, "hace falta el audio"):
            self.make(part={"from": 0.8, "to": 1.6})

    def test_written_by_the_planner(self):
        seen = []
        pick = planner.pick
        with mock.patch.object(planner, "pick", side_effect=lambda *a, **k: seen.append(pick(*a, **k)) or seen[-1]):
            self.make(write=True, seconds=3)
        self.assertEqual(len(seen), 15)
        self.assertTrue(all(0 <= c < planner.CODES for c in seen))

    def test_starts_again(self):
        """Si a los tres pasos se le da otra partitura u otro ruido, sale lo mismo que si los hubiera tenido desde el principio, y las demas piezas no se enteran."""
        box = engine.Engine(self.dir)
        with torch.no_grad():
            texts, words = box.read(["Trap"], "[Intro]")
            one, two = (torch.randn(1, 60, 64, generator=torch.Generator().manual_seed(k)) for k in (1, 2))
            seen, bar = [], []

            def look(n, z, score):
                seen.append((n, z.shape, torch.equal(score, two)))
                times = len([x for x in seen if x[0] == n])
                return (two, 0) if n == 1 and times == 1 else (score, 1) if n == 2 and times == 1 else None

            got = box.compose(texts, words, 60, [5, 6, 7], scores=[one], look=look, told=bar.append)
            plain, other = box.compose(texts, words, 60, [5, 6, 7 + engine.FRESH], scores=[one]), box.compose(texts, words, 60, [6], scores=[two])
        self.assertEqual(seen, [(0, (60, 64), False), (1, (60, 64), False), (1, (60, 64), True), (2, (60, 64), False), (2, (60, 64), False)])
        for a, b in zip(got, (plain[0], other[0], plain[2])):
            self.assertLess(float((a - b).abs().max()), 1e-4)
        self.assertGreater(float((got[1] - plain[1]).abs().max()), 1e-4)
        self.assertEqual(bar, sorted(bar))
        self.assertLessEqual(bar[-1], 1)

    def test_what_it_writes_goes_at_the_asked_tempo(self):
        reads = iter([(108.0, 5.0), (120.01, 6.0), (120.0, 1.2)])
        with mock.patch.object(rhythm, "tempo", side_effect=lambda z, asked: next(reads)):
            r, (x, y) = self.make(write=True, seconds=3, seeds=[3, 4], form=[[0, 1], [3, 1]], groove=self.base)
        self.assertEqual(r["files"][0]["tempo"], {"written": 108.0, "bpm": 120.01, "clear": 6.0, "again": True, "form": False, "tries": 0, "one": r["files"][0]["tempo"]["one"]})
        self.assertEqual(r["files"][1]["tempo"], {"written": 120.0, "bpm": 120.0, "clear": 1.2, "again": False, "form": False, "tries": 0})  # no se oye el pulso: se queda como esta
        self.assertEqual([x.shape, y.shape], [(144000, 2)] * 2)
        with mock.patch.object(rhythm, "Fit", side_effect=AssertionError("aqui no se compone nada")):
            self.assertNotIn("tempo", self.make()[0]["files"][0])
            self.make(base={"path": self.base, "strength": 0.9, "follow": True})
            self.make(write=True, seconds=3, bpm=0)

    def test_writes_several_at_once(self):
        """Varias a la vez dan lo mismo que de una en una, y no falta el ultimo trozo de segundo."""
        box = engine.Engine(self.dir)
        three = planner.write(box, "Trap", "[Verse]", 2.4, [5, 6, 7], 140, "A minor")
        self.assertEqual([len(x) for x in three], [15, 15, 15])
        self.assertEqual(len({tuple(x) for x in three}), 3)
        for seed, codes in zip((5, 6, 7), three):
            self.assertEqual(planner.write(box, "Trap", "[Verse]", 2.4, [seed], 140, "A minor"), [codes])
        # Un principio ya escrito se queda como esta, y sigue desde ahi; con otro principio, otra cancion.
        w = planner.Writer(box, "Trap", "[Verse]", 2.4, 140, "A minor")
        begun = w.write([5, 6], until=6)
        self.assertEqual(begun, [three[0][:6], three[1][:6]])
        rest = w.write([5, 6], begun)
        self.assertEqual([x[:6] for x in rest], begun)
        self.assertEqual([len(x) for x in rest], [15, 15])
        self.assertEqual(w.write([5, 6], rest), rest)  # ya esta entera
        self.assertNotEqual(w.write([5], [[1, 2, 3]])[0][3:], rest[0][3:])
        w.close()

    def test_says_where_each_verse_is(self):
        r, _ = self.make(tags="[Verse]\nhola que tal\nadios amor", language="es", seeds=[3, 4], write=True, seconds=3)
        for f in r["files"]:
            self.assertEqual([v["text"].replace(" ", "") for v in f["verses"]], ["holaquetal", "adiosamor"])  # el lector de juguete separa las letras
            self.assertTrue(all(0 <= v["from"] < v["to"] <= 3.1 for v in f["verses"]))
        self.assertNotIn("verses", self.make()[0]["files"][0])  # sin letra no hay nada que decir
        with mock.patch.object(engine, "LONG_LYRICS", 20):
            with self.assertRaisesRegex(ValueError, "demasiado larga"):
                self.make(tags="[Verse]\nhola que tal", language="es")

    def test_joins_are_not_heard(self):
        """Por trozos sale lo mismo que entero: en las uniones no hay ni un salto."""
        box = engine.Engine(self.dir)
        with torch.no_grad():
            z = torch.randn(1, 60, 64, generator=torch.Generator().manual_seed(1))
            parts = box.play([z])[0]
            back = box.listen(self.sound[:115200].T.copy())
            with mock.patch.object(engine, "WINDOW", 4000):
                whole, once = box.play([z])[0], box.listen(self.sound[:115200].T.copy())
        self.assertEqual(parts.shape, (2, 115200))
        self.assertEqual(tuple(back.shape), (1, 60, 64))
        self.assertLess(np.abs(parts - whole).max(), 2e-3 * np.abs(whole).max())
        self.assertLess(float((back - once).abs().max()), 2e-3 * float(once.abs().max()))

    def test_does_not_guess(self):
        with self.assertRaisesRegex(ValueError, "durar"):
            self.make(seconds=1)
        with self.assertRaisesRegex(ValueError, "Falta bajar"):
            self.make(model="large")
        with mock.patch.object(weights, "unverified", return_value=["normal.safetensors"]):
            with self.assertRaisesRegex(ValueError, "no se han comprobado"):
                self.make()

    def test_a_model_with_missing_pieces(self):
        box = engine.Engine(self.dir)
        with mock.patch.object(engine, "MUSIC", dict(engine.MUSIC, num_hidden_layers=3)):
            with self.assertRaisesRegex(ValueError, "faltan piezas"):
                box._music_net()


class PackageTest(unittest.TestCase):
    def test_packages_have_fingerprints(self):
        with open(os.path.join(WORKER, "requirements-music.txt"), encoding="utf-8") as f:
            text = f.read()
        blocks = re.findall(r"^([\w.-]+)==([\w.]+)[^\n]*\\\n((?:\s+--hash=sha256:[0-9a-f]{64}(?: \\)?\n)+)", text, re.M)
        self.assertEqual(len(blocks), len(re.findall(r"^[\w.-]+==", text, re.M)))
        names = {n: v for n, v, _ in blocks}
        for need in ("diffusers", "transformers", "safetensors", "tokenizers", "huggingface-hub", "numpy", "pyyaml", "regex"):
            self.assertIn(need, names)
        self.assertNotIn("torch", names)
        for other in ("requirements.txt", "requirements-music-torch.txt", "requirements-music-cuda.txt"):
            with open(os.path.join(WORKER, other), encoding="utf-8") as f:
                self.assertIn("numpy==" + names["numpy"], f.read())
        with open(os.path.join(WORKER, "requirements.txt"), encoding="utf-8") as a, open(os.path.join(WORKER, "requirements-music-torch.txt"), encoding="utf-8") as b:
            version = re.compile(r"^torch==([\w.]+)", re.M)
            self.assertEqual(version.search(a.read())[1], version.search(b.read())[1])

    def test_goes_in_the_installer(self):
        with open(os.path.join(os.path.dirname(os.path.dirname(WORKER)), "tools", "package_windows.sh"), encoding="utf-8") as f:
            script = f.read()
        for name in ("music_worker.py", "surge_music", "requirements-music.txt", "requirements-music-torch.txt", "requirements-music-cuda.txt"):
            self.assertIn(name, script)

    def test_starts_without_torch(self):
        """Arrancar y decir que falta algo no puede tardar lo que tarda PyTorch."""
        code = "import sys; sys.path.insert(0, %r); import music_worker; print('torch' in sys.modules)" % WORKER
        self.assertEqual(subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, timeout=60).stdout.strip(), "False")

    def test_unknown_order(self):
        r = subprocess.run([sys.executable, "-I", os.path.join(WORKER, "music_worker.py"), "canta", "x.json"], capture_output=True, text=True, timeout=60)
        self.assertEqual(r.returncode, 2)
        self.assertEqual(json.loads(r.stdout)["event"], "error")
