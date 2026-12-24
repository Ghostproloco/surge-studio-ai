"""Pruebas del compás (python -m unittest desde ai/worker): de canciones inventadas, con su batería, su bajo y sus acordes, y de sílabas puestas en sitios
conocidos, tiene que salir su tempo y cuál de los pulsos es el uno; y de lo que no lleva compás, nada. Sin modelos ni grabaciones."""
import io
import os
import sys
import time
import unittest

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from surge_voice import bars, manner

SR = 16000
# Bombo, caja y platillos, por la semicorchea del compás en la que caen.
STYLES = {
    "trap": (140, 4, (0, 7, 10), (8,), range(0, 16, 2)),            # la caja, en el tercer pulso
    "trap rápido": (166, 4, (0, 6, 10), (8,), range(0, 16, 2)),     # se cuenta a 83
    "reggaetón": (95, 4, (0, 4, 8, 12), (3, 6, 11, 14), range(0, 16, 2)),
    "pop": (118, 4, (0, 8, 10), (4, 12), range(0, 16, 2)),
    "house": (124, 4, (0, 4, 8, 12), (4, 12), (2, 6, 10, 14)),
    "balada": (68, 4, (0, 10), (4, 12), range(0, 16, 4)),           # se cuenta a 136
    "corrido": (142, 3, (0,), (4, 8), ()),                          # de tres por cuatro
}


def song(bpm, num, kick, snare, hats, seconds=70, seed=0, drums=True, chords=True):
    """Una canción inventada, empezada por cualquier sitio. Devuelve (sonido, segundo de un uno, lo que dura un pulso)."""
    r, beat, n = np.random.default_rng(seed), 60 / bpm, SR
    t = np.arange(n) / SR
    boom = np.sin(2 * np.pi * (48 * t + 3 * (1 - np.exp(-t * 30)))) * np.exp(-t * 11)
    clap = r.standard_normal(n) * np.exp(-t * 28) * .5 + np.sin(2 * np.pi * 190 * t) * np.exp(-t * 35) * .3
    tick = np.diff(r.standard_normal(n + 1)) * np.exp(-t * 90) * .2
    total = int(seconds / beat / num) + 3
    out = np.zeros(int((total * num + 4) * beat * SR) + 2 * n)
    roots = r.permutation([0, 3, 5, 7, 8, 10])[:4]
    for bar in range(total):
        first = bar * num * beat
        put = lambda step, x: out.__setitem__(slice(i := int((first + step * beat / 4) * SR), i + len(x)), out[i:i + len(x)] + x)
        if drums and bar % 16 >= 4:   # cada dieciséis compases, cuatro sin batería
            for steps, x in ((kick, boom), (snare, clap), (hats, tick)):
                for s in steps:
                    put(s, x * r.uniform(.8, 1.1))
        if chords:
            size = int(num * beat * SR)
            u, root = np.arange(size) / SR, 45 + int(roots[bar % 4])
            tone = lambda m, k: sum(np.sin(2 * np.pi * 440 * 2 ** ((m - 69) / 12) * h * u + h) / h for h in range(1, k))
            put(0, .16 * np.exp(-u * .8) * np.minimum(1, u / .01) * sum(tone(root + 12 + i, 5) for i in (0, 3, 7)) * np.minimum(1, (u[-1] - u) / .02))
            put(0, .5 * np.exp(-u * 1.2) * np.minimum(1, u / .005) * tone(root - 12, 3) * np.minimum(1, (u[-1] - u) / .02))
    cut = r.uniform(0, 2 * num * beat)
    out = out[int(cut * SR): int((cut + seconds) * SR)]
    return (out / np.abs(out).max() * .7).astype(np.float32), -cut, beat


def listen(x, size=48000):
    ear = bars.Ear()
    for a in range(0, len(x), size):
        ear.feed(x[a:a + size])
    return ear.done()


FLOW = [[0, 2, 3, 4, 6, 8, 10, 11, 12], [-2, 0, 1, 2, 4, 6, 7, 8, 12], [0, 3, 4, 6, 8, 11, 12], [-1, 0, 2, 4, 5, 6, 8, 10, 12, 14], [2, 4, 6, 8, 10, 12]]


def sung(bpm, count=40, seed=0, jitter=.015, lost=.08):
    """Sílabas de una voz sola: (segundos, tono en semitonos). Se apoya más en el primer y en el tercer pulso."""
    r, at, high = np.random.default_rng(seed), [], []
    for bar in range(count):
        if bar % 8 == 7:
            continue
        for s in FLOW[int(r.integers(len(FLOW)))]:
            if r.random() > lost:
                at.append((bar * 16 + s + 16) * 15 / bpm + r.normal(0, jitter) + 3.3)
                high.append(57 + r.normal(0, 1.5) + {0: 2.5, 8: 2.0, 4: .8, 12: .8}.get(s % 16, 0))
    o = np.argsort(at)
    return np.array(at)[o], np.array(high)[o]


class Musica(unittest.TestCase):
    def test_tempo_y_uno(self):
        """De cada estilo: el tempo, contado entre 80 y 160; el pulso, en su sitio; y el uno."""
        for k, (name, (bpm, num, *drums)) in enumerate(STYLES.items()):
            with self.subTest(name):
                x, first, beat = song(bpm, num, *drums, seed=k)
                g = bars.grid(listen(x))
                self.assertIsNotNone(g)
                self.assertEqual((g.num, g.by), (num, "music"))
                self.assertTrue(80 <= g.bpm < 160)
                times = {136.0: 2, 83.0: .5}.get(round(g.bpm, 0), 1)
                self.assertAlmostEqual(g.bpm / times, bpm, delta=.1)
                spot = (g.beats - first) / beat * max(1, times)
                self.assertLess(np.abs(spot - np.round(spot)).max() * beat, .02)       # a menos de 20 ms
                self.assertGreater(g.beats[-1], 68)
                self.assertLess(g.beats[0], .8)
                self.assertIsNotNone(g.one, name)
                self.assertGreaterEqual(g.sure, .8)
                ones = (g.beats[g.one::num] - first) / beat % (num / (2 if times == 2 else 1))
                self.assertLess(np.abs((ones + .5) % (num / (2 if times == 2 else 1)) - .5).max(), .1, name)

    def test_a_trozos_y_guardado(self):
        """Dándosela de otra manera sale lo mismo; los golpes son los de siempre; y guardada ocupa poco y vuelve igual."""
        x, _first, _beat = song(*STYLES["pop"], seconds=40, seed=3)
        a, b = listen(x), listen(x, 7777)
        self.assertEqual(sorted(a), ["chroma", "deep", "env", "quick", "tone"])
        for k in a:
            self.assertEqual(a[k].dtype, np.uint8)
            np.testing.assert_allclose(a[k].astype(int), b[k].astype(int), atol=1, err_msg=k)
        np.testing.assert_array_equal(a["env"], manner.hits(x))
        self.assertLess(sum(v.nbytes for v in a.values()), 40 * 1600)
        f = io.BytesIO()
        np.savez(f, **a)
        f.seek(0)
        with np.load(f, allow_pickle=False) as z:
            g, h = bars.grid({k: z[k] for k in z.files}), bars.grid(a)
        np.testing.assert_array_equal(g.beats, h.beats)
        self.assertEqual((g.one, g.sure), (h.one, h.sure))

    def test_solo_los_golpes(self):
        """Las voces entrenadas antes solo guardaron los golpes: hay pulso, y del uno no se dice nada."""
        x, first, beat = song(*STYLES["pop"], seconds=50, seed=5)
        g = bars.grid({"env": manner.hits(x)})
        self.assertAlmostEqual(g.bpm, 118, delta=.1)
        self.assertIsNone(g.one)
        spot = (g.beats - first) / beat
        self.assertLess(np.abs(spot - np.round(spot)).max() * beat, .02)

    def test_sin_nada_que_diga_el_uno(self):
        """Un bombo en cada pulso y ya está: hay tempo, pero cualquiera podría ser el uno."""
        x, _first, _beat = song(120, 4, (0, 4, 8, 12), (), (), seconds=60, seed=1, chords=False)
        g = bars.grid(listen(x))
        self.assertAlmostEqual(g.bpm, 120, delta=.1)
        self.assertIsNone(g.one)
        self.assertLess(g.sure, .8)

    def test_sin_pulso(self):
        r = np.random.default_rng(1)
        rain = np.convolve(r.standard_normal(SR * 50), np.ones(200) / 200, "same").astype(np.float32)
        talk = np.zeros(SR * 60, np.float32)
        for t in np.cumsum(r.gamma(5, .06, 190)):
            i = int(t * SR)
            if i + 3000 < len(talk):
                talk[i:i + 3000] += (r.standard_normal(3000) * np.exp(-np.arange(3000) / 700) * r.uniform(.2, 1)).astype(np.float32)
        two = np.concatenate([song(*STYLES["pop"], seconds=40, seed=7)[0], song(*STYLES["reggaetón"], seconds=40, seed=8)[0]])   # dos canciones pegadas
        for name, x in (("lluvia", rain), ("golpes sueltos", talk), ("dos canciones", two), ("silencio", np.zeros(SR * 40, np.float32)), ("muy corta", rain[:SR * 5]), ("vacía", rain[:0])):
            with self.subTest(name):
                self.assertIsNone(bars.grid(listen(x)))

    def test_las_silabas_ayudan(self):
        """Saber cuándo entra cada sílaba no estropea nada, vengan como vengan."""
        bpm, num, *drums = STYLES["reggaetón"]
        x, first, beat = song(bpm, num, *drums, seconds=60, seed=2)
        heard, a = listen(x), None
        for on in (None, [], sung(bpm, 20)[0] + first, np.sort(np.random.default_rng(0).uniform(0, 60, 200))):
            g = bars.grid(heard, on)
            a = a or g
            self.assertEqual((g.one, g.num), (a.one, a.num))

    def test_deprisa(self):
        """Contarla es un momento: lo que se tarda en entrenar no se nota."""
        x, _first, _beat = song(*STYLES["trap"], seconds=70, seed=9)
        t = time.process_time()
        bars.grid(listen(x))
        self.assertLess(time.process_time() - t, 3)


class Voz(unittest.TestCase):
    def test_tempo(self):
        for k, (bpm, count) in enumerate(((90, 48), (97.5, 40), (117, 60), (140, 64), (156, 70), (74, 40))):
            t, _high = sung(bpm, count, seed=k)
            g = bars.grid_by_voice(t)
            self.assertIsNotNone(g, bpm)
            self.assertEqual(g.by, "voice")
            self.assertAlmostEqual(g.bpm, bpm if bpm >= 80 else 2 * bpm, delta=.25)
            step = g.step(t, 4)
            self.assertGreater(abs(np.exp(2j * np.pi * step).mean()), .5)  # caen en las semicorcheas

    def test_apoyos(self):
        """Con el tono de cada sílaba se sabe en qué parte del pulso cae; sin él, puede ir corrida y lo dice."""
        right = 0
        for k in range(6):
            bpm = 84 + 11 * k
            t, high = sung(bpm, 56, seed=20 + k)
            g = bars.grid_by_voice(t, high)
            spot = (g.beats[3:-3] - 3.3) * bpm / 60
            right += np.abs(spot - np.round(spot)).max() < .12
            self.assertGreater(g.firm, .7)
            if g.one is not None:
                one = (g.beats[g.one::4] - 3.3) * bpm / 60 % 4
                self.assertLess(np.abs((one + 2) % 4 - 2).max(), .2)
            self.assertLess(bars.grid_by_voice(t).firm, .8)
        self.assertEqual(right, 6)

    def test_sin_compas(self):
        """Al azar, a trozos pegados o sin metrónomo: nada."""
        r = np.random.default_rng(2)
        t, _high = sung(100, 60, seed=1)
        parts, at = [], 0.0
        for p in np.array_split(t, 14):  # las frases, sin los silencios de verdad
            parts.append(p - p[0] + at)
            at += p[-1] - p[0] + r.uniform(.4, 2.2)
        for name, x in (("al azar", np.cumsum(r.gamma(6, .04, 400))), ("a trozos", np.concatenate(parts)), ("sin metrónomo", t + np.interp(t, np.arange(0, 200, 7.0), np.cumsum(r.normal(0, .16, 29)))),
                        ("poca", t[:50]), ("ninguna", t[:0]), ("todas juntas", np.full(90, 3.0))):
            with self.subTest(name):
                self.assertIsNone(bars.grid_by_voice(x))

    def test_lo_que_dice_el_nombre(self):
        """El tempo del nombre cuenta, contado como sea, pero no manda: si la voz va a otro, el de la voz."""
        t, _high = sung(92, 48, seed=4)
        for hint in (None, 92, 184, 46, 140):
            self.assertAlmostEqual(bars.grid_by_voice(t, hint=hint).bpm, 92, delta=.2)

    def test_desordenadas(self):
        t, high = sung(110, 48, seed=6)
        o = np.random.default_rng(0).permutation(len(t))
        high[::9] = np.nan
        a, b = bars.grid_by_voice(t, high), bars.grid_by_voice(t[o], high[o])
        np.testing.assert_allclose(a.beats, b.beats)
        self.assertEqual(a.one, b.one)


class Rejilla(unittest.TestCase):
    def test_pasos(self):
        g = bars.Grid(10 + np.arange(40) * .5, 4, 2, .9)
        self.assertEqual(g.bpm, 120)
        self.assertAlmostEqual(g.step(11.0, 4), 0)       # el uno
        self.assertAlmostEqual(g.step(11.125, 4), 1)     # la semicorchea de después
        self.assertAlmostEqual(g.step(12.5, 3), 9)       # tres pulsos, en tresillos
        self.assertAlmostEqual(g.step(9.0, 4), -16)      # antes del primero, y después del último, se sigue contando igual
        self.assertAlmostEqual(g.step(31.0, 4), 160)
        np.testing.assert_allclose(g.step([11, 11.25, 10.5], 4), [0, 2, -4])
        self.assertAlmostEqual(bars.Grid(np.arange(9) * .5).step(1.0, 4), 8)  # sin saber el uno, desde el primer pulso
        self.assertEqual(bars.Grid(np.arange(9) * 60 / 79.99).bpm, 80)

    def test_tempo_en_el_nombre(self):
        for name, bpm in (("Mi tema (acapella) 140bpm.wav", 140), ("voz 95,5 BPM.mp3", 95.5), ("Tema.92bpm.wav", 92), ("BPM_128 coro.wav", 128), ("100 - bpm", 100), ("140BPMFmin.wav", 140),
                          ("Mi tema 2024 320kbps.mp3", None), ("1995bpm", None), ("rap 90.wav", None), ("3.20 min.wav", None), ("20 bpm", None), ("", None), (None, None)):
            self.assertEqual(bars.tempo_in_name(name), bpm, name)


if __name__ == "__main__":
    unittest.main()
