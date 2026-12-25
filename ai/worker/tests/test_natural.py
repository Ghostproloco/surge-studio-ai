"""Pruebas del modo natural: conversion y entrenamiento (python -m unittest desde ai/worker). Solo audio sintetico."""
import io
import os
import sys
import tempfile
import unittest
from unittest import mock

import numpy as np
import torch
from scipy import signal

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

from surge_voice import audio_io, pipeline, synth, trainer  # noqa: E402
from surge_voice import natural as nat  # noqa: E402
from test_train import TINY, fake_dataset, run_worker, tiny_req, voice  # noqa: E402
from test_voice import BASE, CFG_SMALL, HAS_BASE, FakeHubert, FakeRmvpe, make_rvc_ckpt  # noqa: E402

SR = 16000


def db(x):
    return 10 * np.log10(np.mean(np.square(x, dtype=np.float64)) + 1e-12)


def salience(cents_by_frame, power=0.8, width=25.0):
    """Salida de RMVPE inventada: una campana en cada tono pedido (lista de listas de (cents, fuerza))."""
    out = np.zeros((len(cents_by_frame), 360), np.float32)
    for t, peaks in enumerate(cents_by_frame):
        for c, p in peaks:
            out[t] = np.maximum(out[t], p * np.exp(-0.5 * ((nat.CENTS - c) / width) ** 2))
    return out


def hz(cents):
    return 10 * 2 ** (cents / 1200)


class LevelTest(unittest.TestCase):
    def setUp(self):
        t = np.arange(SR * 6) / SR
        self.voice = np.sin(2 * np.pi * 200 * t) * (0.6 + 0.4 * np.sin(2 * np.pi * 4 * t))
        self.voice[: SR * 1] = 0
        self.voice[int(SR * 3.2) : int(SR * 3.8)] = 0
        self.noise = np.random.RandomState(0).randn(len(t)) * 1e-4

    def test_activity_marks_voice_and_not_background(self):
        a = nat.activity(self.voice * 0.3 + self.noise)
        self.assertLess(a[:90].max(), 0.05)
        self.assertGreater(a[110:310].min(), 0.95)
        self.assertLess(a[335:372].max(), 0.05)
        self.assertGreater(a[385:595].min(), 0.95)

    def test_quiet_phrases_are_raised_and_background_is_not(self):
        x = self.voice * 0.3
        x[: int(SR * 3.5)] *= 0.05
        y = nat.level_ride(x + self.noise)
        a, b = db(y[int(SR * 1.3) : int(SR * 3.0)]), db(y[int(SR * 4.2) : int(SR * 5.8)])
        self.assertLess(abs(a - b), 2.0)
        self.assertGreater(a, -26)
        self.assertLess(db(y[: int(SR * 0.7)]), -52)  # el ruido sube como mucho lo que la frase de al lado
        self.assertLessEqual(np.abs(y).max(), 1.0)


class PitchTest(unittest.TestCase):
    def track(self, frames):
        return nat.track_pitch(*nat.pitch_peaks(salience(frames)))

    def test_follows_a_glide_exactly(self):
        c = np.linspace(4800, 6000, 120)
        f = self.track([[(v, 0.7)] for v in c])
        self.assertLess(np.abs(1200 * np.log2(f / hz(c))).max(), 6)

    def test_octave_jumps_are_repaired(self):
        frames = [[(5000, 0.5)] for _ in range(80)]
        for t in (20, 21, 50):  # dos golpes en los que la octava de arriba parece mas fuerte
            frames[t] = [(5000, 0.3), (6200, 0.75)]
        f = self.track(frames)
        self.assertLess(np.abs(1200 * np.log2(f / hz(5000))).max(), 10)

    def test_a_real_octave_leap_is_kept(self):
        f = self.track([[(5000, 0.7)] for _ in range(40)] + [[(6200, 0.7)] for _ in range(40)])
        self.assertAlmostEqual(float(f[10]), hz(5000), delta=1)
        self.assertAlmostEqual(float(f[70]), hz(6200), delta=2)

    def test_noise_is_not_a_note(self):
        rng = np.random.RandomState(1)
        frames = [[(rng.uniform(3000, 7000), rng.uniform(0.0, 0.06))] for _ in range(100)]
        self.assertEqual(int((nat.tidy_pitch(self.track(frames)) > 0).sum()), 0)

    def test_tidy_joins_short_gaps_only(self):
        f = np.full(60, 200.0)
        f[20:23] = 0  # 30 ms: hueco
        f[40:50] = 0  # 100 ms: silencio de verdad
        f[45:47] = 300  # tono suelto de 20 ms dentro del silencio
        g = nat.tidy_pitch(f)
        self.assertTrue(np.allclose(g[18:25], 200))
        self.assertTrue((g[40:50] == 0).all())


class RangeTest(unittest.TestCase):
    VOICE = {"low": 90.0, "mid": 120.0, "high": 180.0}

    def take(self, hz):
        return np.concatenate((np.zeros(50), hz * 2 ** (np.linspace(-4, 4, 400) / 12), np.zeros(50)))

    def test_pitch_range(self):
        r = nat.pitch_range(self.take(200.0))
        self.assertAlmostEqual(r["mid"], 200.0, delta=2)
        self.assertLess(r["low"], 170)
        self.assertGreater(r["high"], 235)
        self.assertIsNone(nat.pitch_range(np.zeros(500)))

    def test_moves_by_octaves_or_semitones(self):
        for hz, octaves, free in ((240.0, -12, -12), (130.0, 0, -1), (62.0, 12, 11), (440.0, -24, -22), (170.0, 0, -6)):
            self.assertEqual(nat.best_shift(self.take(hz), self.VOICE), octaves, hz)
            self.assertAlmostEqual(nat.best_shift(self.take(hz), self.VOICE, 1), free, delta=2)
        self.assertEqual(nat.best_shift(np.zeros(100), self.VOICE), 0)
        self.assertEqual(nat.best_shift(self.take(200.0), None), 0)


class ConsonantTest(unittest.TestCase):
    def test_round_trip(self):
        x = np.random.RandomState(0).randn(48000)
        y = nat._istft(nat._stft(x, 960, 240), 960, 240, len(x))
        self.assertLess(np.abs(x - y).max(), 1e-9)

    def test_brings_the_real_attack_with_the_new_colour(self):
        sr, rng = 48000, np.random.RandomState(0)
        n = sr
        f0 = np.where(np.arange(101) < 50, 150.0, 0.0)  # media vocal, media consonante
        t = np.arange(n) / sr
        vowel = np.where(t < 0.5, np.sin(2 * np.pi * 150 * t) * 0.3, 0)
        src = vowel + np.where((t > 0.60) & (t < 0.64), rng.randn(n) * 0.2, 0)  # golpe corto de 40 ms
        made = vowel + np.where((t > 0.55) & (t < 0.70), rng.randn(n) * 0.05, 0)  # el modelo lo emborrona
        out = nat.real_consonants(made.astype(np.float32), src, sr, f0, 1.0)
        a = int(0.40 * sr)
        self.assertLess(np.abs(out[:a] - made[:a]).max(), 1e-4)  # la vocal no se toca
        inside, outside = db(out[int(0.605 * sr) : int(0.635 * sr)]), db(out[int(0.66 * sr) : int(0.69 * sr)])
        self.assertGreater(inside - outside, 15)
        same = nat.real_consonants(made.astype(np.float32), src, sr, f0, 0.0)
        self.assertTrue(np.array_equal(same, made.astype(np.float32)))

    def test_air_above_the_model_comes_from_the_take(self):
        sr, rng = 48000, np.random.RandomState(0)
        src = rng.randn(sr) * 0.1
        made = pipeline.resample(pipeline.resample(src, sr, 32000), 32000, sr)  # nada por encima de 16 kHz
        out = nat.real_consonants(made, src, sr, np.zeros(101), 0.5, model_sr=32000)
        top = lambda v: db(np.fft.irfft(np.where(np.fft.rfftfreq(sr, 1 / sr) > 17500, np.fft.rfft(v), 0)))
        self.assertLess(top(made), top(src) - 25)
        self.assertGreater(top(out), top(src) - 5)


class DynamicsTest(unittest.TestCase):
    def test_restores_each_phrase_and_silence(self):
        sr = 40000
        t16, t = np.arange(SR * 4) / SR, np.arange(sr * 4) / sr
        shape = lambda t: np.where(t < 2, 0.05, 0.4) * ((t % 1) > 0.25)
        x16 = np.sin(2 * np.pi * 220 * t16) * shape(t16)
        y = np.sin(2 * np.pi * 180 * t) * 0.2  # el modelo lo saca todo igual y ademas rellena los silencios
        out = nat.follow_dynamics(y.astype(np.float32), sr, x16, 1.0, 1.0, nat.activity(x16))
        self.assertLess(abs(db(out[int(sr * 0.5) : int(sr * 0.9)]) - db(x16[int(SR * 0.5) : int(SR * 0.9)])), 1.5)
        self.assertLess(abs(db(out[int(sr * 3.5) : int(sr * 3.9)]) - db(x16[int(SR * 3.5) : int(SR * 3.9)])), 1.5)
        self.assertLess(db(out[int(sr * 2.13) : int(sr * 2.17)]), -60)

    def test_all_silence_gives_silence(self):
        x = np.random.RandomState(0).randn(SR) * 1e-7
        out = nat.follow_dynamics(np.ones(40000, np.float32) * 0.1, 40000, x, 1, 1, np.zeros(101))
        self.assertEqual(float(np.abs(out).max()), 0.0)

    def test_join_keeps_length_and_power(self):
        rng = np.random.RandomState(0)
        a, b = rng.randn(5000), rng.randn(4000)
        y = nat.join([a, b], 1600)
        self.assertEqual(len(y), 5000 + 4000 - 1600)
        self.assertLess(abs(db(y[3400:5000]) - 0.0), 0.4)
        self.assertLess(np.abs(y[:3400] - a[:3400]).max(), 1e-6)


class SteadyTest(unittest.TestCase):
    """La ondulacion que quita los tonos fijos: la voz vuelve exacta y los tonos se deshacen."""

    SR, HOP = 40000, 400

    def sung(self, f0, sway=None):
        """Voz de armonicos con el tono `f0` (un valor por trama), ondulado o no."""
        f = np.repeat(np.asarray(f0, np.float64) * (1 + (0 if sway is None else sway)), self.HOP)
        ph = 2 * np.pi * (np.cumsum(f) - f) / self.SR
        return sum(np.sin(k * ph + k) / k for k in range(1, 40)) * 0.1

    def test_the_voice_comes_back_exactly(self):
        n = 600
        sway = nat.wobble(n)
        y = nat.steady(self.sung(np.full(n, 180.0), sway), sway, self.HOP)
        ref = self.sung(np.full(n, 180.0))
        self.assertEqual(len(y), len(ref))
        cut = slice(2000, -2000)
        self.assertLess(db(y[cut] - ref[cut]) - db(ref[cut]), -45)

    def test_fixed_tones_are_scattered(self):
        n = 1200
        sway = nat.wobble(n)
        t = np.arange(n * self.HOP) / self.SR
        for tone in (1000, 2000, 5000):
            x = np.sin(2 * np.pi * tone * t)
            y = nat.steady(x, sway, self.HOP)
            w = np.hanning(len(x))
            peak = lambda s: 20 * np.log10(np.abs(np.fft.rfft(s * w)).max())
            self.assertLess(peak(y), peak(x) - 12, tone)
            self.assertLess(abs(db(y) - db(x)), 0.5, tone)  # no se pierde energia: se reparte

    def test_small_bounded_and_repeatable(self):
        d = nat.wobble(30000)  # cinco minutos
        self.assertTrue(np.array_equal(d, nat.wobble(30000)))
        self.assertAlmostEqual(float(np.sqrt(np.mean(d * d))), nat.WOBBLE, delta=0.002)
        self.assertLessEqual(np.abs(d).max(), 4 * nat.WOBBLE)
        self.assertLess(np.abs(np.cumsum(d)).max() * 0.01, 0.004)  # segundos que se mueve una silaba: no se nota
        self.assertEqual(len(nat.wobble(0)), 0)
        self.assertFalse(nat.wobble(50, 0).any())
        x = np.ones(10, np.float32)
        self.assertIs(nat.steady(x, np.zeros(0), 4), x)

    def test_only_the_natural_mode_uses_it_and_the_coarse_pitch_is_not_moved(self):
        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        model, _ = synth.load_rvc_model(torch.load(io.BytesIO(raw), weights_only=True))
        conv = pipeline.Converter(FakeHubert(), SalienceRmvpe())
        seen = []
        real = model.infer
        model.infer = lambda feats, lengths, pitch, pitchf, *a: (seen.append((pitch.clone(), pitchf.clone())), real(feats, lengths, pitch, pitchf, *a))[1]
        x = (np.sin(2 * np.pi * 150 * np.arange(SR * 2) / SR) * 0.2).astype(np.float32)
        for natural in (None, {"wobble": 0.0}, {}):
            conv.rmvpe = SalienceRmvpe() if natural is not None else FakeRmvpe()
            conv.convert(x, SR, model, "v2", SR, natural=natural)
        mid = [f[0, 120:280].numpy() for _, f in seen]
        self.assertLess(mid[0].std(), 0.2)
        self.assertLess(mid[1].std(), 0.2)
        self.assertAlmostEqual(float(mid[2].std() / mid[2].mean()), nat.WOBBLE, delta=0.006)
        self.assertTrue(torch.equal(seen[1][0], seen[2][0]))


class CommonTest(unittest.TestCase):
    """La voz generada varias veces con la fuente del tono corrida: se queda lo comun, y ni las eses ni el brillo cambian."""

    SR, HOP, N = 40000, 400, 300

    def takes(self, turns):
        """Una voz con copias de cada armonico a 100, 200 y 1000 Hz, que cambian con cada pasada como las del sintetizador, mas brillo y una consonante."""
        t, rng = np.arange(self.N * self.HOP) / self.SR, np.random.RandomState(0)
        f0 = np.where((np.arange(self.N) >= 140) & (np.arange(self.N) < 170), 0.0, 210.0)
        voiced = np.repeat(f0 > 0, self.HOP)
        voice = sum(np.cos(2 * np.pi * 210 * k * t + k) / k for k in range(1, 20)) * voiced
        out = []
        for ms in nat.SHIFTS[turns]:
            copies = sum(0.1 / k * np.cos(2 * np.pi * (210 * k + n) * t - 2 * np.pi * n * ms / 1000) for k in range(1, 10) for n in (100, 200, 1000))
            air = signal.sosfilt(signal.butter(8, 8000, "high", fs=self.SR, output="sos"), rng.randn(len(t))) * 0.1
            out.append(voice + copies * voiced + air + rng.randn(len(t)) * 0.1 * ~voiced)
        return np.array(out, np.float32), voice, f0

    def test_copies_go_away_and_the_rest_stays(self):
        low = signal.butter(6, 4500, fs=self.SR, output="sos")
        left = {}
        for turns in (2, 3):
            takes, voice, f0 = self.takes(turns)
            y = nat.common(takes, f0, self.HOP)
            self.assertEqual((y.shape, y.dtype), (takes[0].shape, np.float32))
            cut = slice(20 * self.HOP, 120 * self.HOP)
            noise = lambda v: db(signal.sosfiltfilt(low, v - voice)[cut])
            left[turns] = noise(y) - noise(takes[0])
            bright = signal.butter(8, 7500, "high", fs=self.SR, output="sos")
            self.assertLess(db(signal.sosfiltfilt(bright, y - takes[0])), db(signal.sosfiltfilt(bright, takes[0])) - 50)
            hiss = slice(146 * self.HOP, 164 * self.HOP)  # la consonante es la de la primera pasada, muestra a muestra
            self.assertLess(np.abs(y[hiss] - takes[0][hiss]).max(), 1e-6)
        self.assertLess(left[2], -4)
        self.assertLess(left[3], -14)

    def test_first_pass_is_the_voice_of_always(self):
        torch.manual_seed(0)
        g = synth.Generator(16, "1", [3, 7, 11], [[1, 3, 5]] * 3, [10, 10, 2, 2], 32, [16, 16, 4, 4], 8, sr=40000).eval()
        x, cond, f0 = torch.randn(1, 16, 90), torch.randn(1, 8, 1), torch.full((1, 90), 210.0)

        def made(*shifts):
            torch.manual_seed(1)
            with torch.no_grad():
                return g.by_parts(x, f0, cond, 40, None, shifts)

        one, two = made(0), made(0, 180)
        self.assertEqual(tuple(two.shape), (2, 1, 90 * 400))
        self.assertLess(float((one[0] - two[0]).abs().max()), 1e-5 * float(one.abs().max()) + 1e-7)
        self.assertGreater(float((two[0] - two[1]).abs().max()), 1e-5)

    def test_as_many_times_as_the_computer_can(self):
        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        model, _ = synth.load_rvc_model(torch.load(io.BytesIO(raw), weights_only=True))
        x = (np.sin(2 * np.pi * 150 * np.arange(SR) / SR) * 0.2).astype(np.float32)
        real, seen, told = model.infer, [], []
        model.infer = lambda *a: (seen.append(len(a[7])), real(*a))[1]

        def convert(slow, natural):
            conv = pipeline.Converter(FakeHubert(), SalienceRmvpe())
            conv.notice = told.append
            with mock.patch.object(pipeline, "SLOW", slow):
                return [conv.convert(x, SR, model, "v2", SR, natural=natural) for _ in range(2)]

        convert(1e9, {})
        self.assertEqual((seen, told), ([2, 2], []))
        a, _ = convert(0.0, {})  # va justo: una, se dice una sola vez y sale lo mismo que pidiendo una
        self.assertEqual((seen[2:], told), ([1, 1], [pipeline.ONCE]))
        self.assertTrue(np.array_equal(a, convert(0.0, {"turns": 1})[0]))
        for asked, done in ((2, 2), (3, 3), (99, 3), (-1, 1)):
            convert(0.0, {"turns": asked})
            self.assertEqual(seen[-1], done, asked)
        self.assertEqual(len(told), 1)
        self.assertEqual(pipeline.Converter(None, None, "cuda").turns(None), 3)


class SalienceRmvpe:
    """Hace de RMVPE: un tono fijo donde hay senal."""

    def salience(self, audio):
        n = len(audio) // 160 + 1
        lv = nat.frame_level(audio, 160, 480)[:n]
        return salience([[(1200 * np.log2(150 / 10), 0.8 if v > -50 else 0.0)] for v in lv])


class NaturalConversionTest(unittest.TestCase):
    def setUp(self):
        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        self.model, _ = synth.load_rvc_model(torch.load(io.BytesIO(raw), weights_only=True))
        self.conv = pipeline.Converter(FakeHubert(), SalienceRmvpe())

    def test_length_silence_and_repeatable(self):
        rng = np.random.RandomState(2)
        for sec, sr_in, sr_out in ((1.37, 44100, 48000), (2.0, 48000, 44100), (0.5, 16000, 32000)):
            n = int(sec * sr_in)
            t = np.arange(n) / sr_in
            x = (np.sin(2 * np.pi * 150 * t) * 0.2 * (t < sec * 0.6) + rng.randn(n) * 1e-5).astype(np.float32)
            y = self.conv.convert(x, sr_in, self.model, "v2", sr_out, transpose=2, natural={})
            self.assertEqual(len(y), int(round(n * sr_out / sr_in)))
            self.assertTrue(np.isfinite(y).all())
            self.assertTrue(np.array_equal(y, self.conv.convert(x, sr_in, self.model, "v2", sr_out, transpose=2, natural={})))
            m = len(y)
            self.assertLess(db(y[int((sec * 0.6 + 0.15) * sr_out) :]), -70)  # donde la toma calla, la voz calla
            self.assertLess(abs(db(y[int(m * 0.1) : int(m * 0.5)]) - db(x[int(n * 0.1) : int(n * 0.5)])), 3.0)

    def test_automatic_key_and_shared_take(self):
        sr = 16000
        t = np.arange(sr * 2) / sr
        x = (np.sin(2 * np.pi * 150 * t) * 0.2).astype(np.float32)
        voice = {"low": 260.0, "mid": 300.0, "high": 340.0}
        y = self.conv.convert(x, sr, self.model, "v2", sr, transpose="auto", natural={}, voice_range=voice)
        self.assertEqual(self.conv.used["transpose"], 12.0)
        self.assertAlmostEqual(self.conv.used["take_range"]["mid"], 150.0, delta=1)
        take = self.conv.prepare(x, sr, True, {})
        z = self.conv.render(take, self.model, "v2", sr, 12.0, natural={})
        self.assertTrue(np.array_equal(y, z))
        with self.assertRaises(ValueError):
            self.conv.render(take, self.model, "v2", sr, 0.0)

    def test_long_input_joins_without_a_step(self):
        sr = 16000
        t = np.arange(sr * 45) / sr
        x = (np.sin(2 * np.pi * 150 * t) * 0.2).astype(np.float32)
        y = self.conv.convert(x, sr, self.model, "v2", sr, natural={"consonants": 0.0})
        self.assertEqual(len(y), len(x))
        lv = nat.frame_level(y, 160, 480)[20:-20]
        self.assertLess(lv.max() - lv.min(), 6.0)


class NaturalTrainingTest(unittest.TestCase):
    def run_it(self, req, pause_at=None):
        steps, epochs = [], []

        def on_step(epoch, total, step, n, g, ls, sec):
            steps.append((g, {k: v for k, v in ls.items() if k != "eta"}))
            self.assertGreaterEqual(ls["eta"], 0.0)
            if g == pause_at:
                open(req["pause_file"], "w").close()

        return trainer.run(req, on_step, epochs.append), steps, epochs

    def test_pause_and_resume_is_identical_and_keeps_the_best(self):
        torch.set_num_threads(1)
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            for d in (a, b):
                fake_dataset(d, n_items=5)
            st, sa, ea = self.run_it(tiny_req(a, epochs=2, natural=True))
            self.assertEqual(st, "done")
            pf = os.path.join(b, "pausa.flag")
            st1, s1, e1 = self.run_it(tiny_req(b, epochs=2, natural=True, pause_file=pf), pause_at=3)
            self.assertEqual(st1, "paused")
            st2, s2, e2 = self.run_it(tiny_req(b, epochs=2, natural=True, pause_file=pf, resume=True))
            self.assertEqual(st2, "done")
            self.assertEqual(sa, s1 + s2)
            self.assertEqual([e["val_conv"] for e in ea], [e["val_conv"] for e in e1 + e2])
            x, y = trainer.load_best(a), trainer.load_best(b)
            self.assertEqual((x["epoch"], x["score"]), (y["epoch"], y["score"]))
            self.assertFalse([k for k in x["G"] if k.startswith("enc_q.")])
            for k in x["G"]:
                self.assertTrue(torch.equal(x["G"][k], y["G"][k]), k)
            for n in ("preview.wav", "preview_real.wav"):
                w, sr = audio_io.read_wav(os.path.join(a, "checkpoints", n))
                self.assertEqual(sr, 40000)
                self.assertGreater(len(w), 40000)

    def test_a_locked_file_does_not_stop_it(self):
        """Otro programa tiene cogido latest.pt al guardar a mitad de vuelta: se avisa una vez y se guarda en el paso siguiente."""
        torch.set_num_threads(1)
        real, left = trainer._save, [1]

        def locked(path, *more):
            if path.endswith("latest.pt") and left:
                left.pop()
                raise PermissionError("Otro programa tiene abierto «latest.pt» y no deja guardarlo.")
            return real(path, *more)

        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            for d in (a, b):
                fake_dataset(d, n_items=5)
            _, sa, _ = self.run_it(tiny_req(a, epochs=2, natural=True))
            pf = os.path.join(b, "pausa.flag")
            with mock.patch.object(trainer, "_save", locked):
                st1, s1, _ = self.run_it(tiny_req(b, epochs=2, natural=True, pause_file=pf), pause_at=1)
            self.assertEqual((st1, len(s1), left), ("paused", 2, []))
            st2, s2, _ = self.run_it(tiny_req(b, epochs=2, natural=True, pause_file=pf, resume=True))
            self.assertEqual((st2, sa), ("done", s1 + s2))  # ni se repite ni se salta un paso

    def test_stops_by_itself_and_does_not_continue(self):
        torch.set_num_threads(1)
        calls = []

        def fake_judge(*a):  # nota inicial, mejora dos epocas y luego se queda igual
            calls.append(1)
            return {1: 3.0, 2: 1.5, 3: 1.0}.get(len(calls), 1.0)

        real = trainer.validate_conversion
        trainer.validate_conversion = fake_judge
        try:
            with tempfile.TemporaryDirectory() as d:
                fake_dataset(d, n_items=3)
                req = tiny_req(d, epochs=60, natural=True, auto=True, patience=3, save_every=50, min_epochs=6)
                st, _, ep = self.run_it(req)
                self.assertEqual(st, "done")
                self.assertTrue(ep[-1]["stopped"])
                self.assertEqual((ep[-1]["best_epoch"], ep[-1]["val_start"]), (2, 3.0))
                self.assertEqual([e["best"] for e in ep], [True, True, False, False, False, False])
                st, more, ep2 = self.run_it(dict(req, resume=True))
                self.assertEqual((st, more, ep2), ("done", [], []))
        finally:
            trainer.validate_conversion = real

    def test_classic_checkpoint_can_continue_in_natural_mode(self):
        torch.set_num_threads(1)
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=4)
            trainer.run(tiny_req(d, epochs=1), lambda *a: None, lambda e: None)
            p = os.path.join(d, "checkpoints", trainer.CKPT)
            ck = torch.load(p, weights_only=True)
            ck.pop("ema")
            for k in ("best", "best_epoch", "stopped"):
                ck["state"].pop(k)
            torch.save(ck, p)
            st, _, ep = self.run_it(tiny_req(d, epochs=2, natural=True, resume=True))
            self.assertEqual((st, len(ep), ep[0]["best_epoch"]), ("done", 1, 2))


class SilenceTest(unittest.TestCase):
    def test_adds_voice_with_silence_only_for_training(self):
        from surge_voice import dataset as dsm

        with tempfile.TemporaryDirectory() as d:
            ids = fake_dataset(d, n_items=6, seconds=2.6)
            ds = os.path.join(d, "dataset")
            quiet = dsm.add_silence(ds, ids, 40000)
            self.assertEqual(len(quiet), 2)
            for i, p in enumerate(quiet):
                w, sr = audio_io.read_wav(os.path.join(ds, "0_gt", p + ".wav"))
                self.assertEqual((len(w), sr), (int(3.8 * 40000), 40000))
                a, b = db(w[:4000]), db(w[-4000:])
                self.assertEqual(a < -100, i % 2 == 1)
                self.assertEqual(b < -100, i % 2 == 0)
                self.assertEqual(audio_io.wav_info(os.path.join(ds, "1_16k", p + ".wav")), (16000, int(3.8 * 16000)))
            r = dsm.voice_range(ds, ids + quiet)
            self.assertEqual((r["low"], r["high"]), (150.0, 250.0))


@unittest.skipUnless(HAS_BASE, "SURGE_VOICE_BASE no apunta a los modelos base")
class WorkerNaturalTest(unittest.TestCase):
    """Todo el camino por la orden del trabajador, con los modelos base de verdad y una voz diminuta."""

    def test_train_export_pitch_and_convert_a_whole_track(self):
        sr = 44100
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "fuente.wav")
            parts = []
            for i in range(11):
                parts += [voice(1.6, sr, 130 + 4 * i, seed=i), np.zeros(sr // 2, np.float32)]
            audio_io.write_wav_float(src, np.concatenate(parts), sr)
            run_dir = os.path.join(d, "voz")
            rc, ev = run_worker("dataset", {"run_dir": run_dir, "inputs": [src], "sample_rate": "40k", "base_dir": BASE,
                                            "device": "cpu", "threads": 1}, d)
            self.assertEqual(rc, 0, ev[-1:])
            rep = ev[-1]
            self.assertEqual((rep["pieces"], rep["train_pieces"], rep["val_pieces"], rep["silence_pieces"]), (11, 10, 1, 2))
            self.assertAlmostEqual(rep["range"]["mid"], 150, delta=8)
            rc, ev = run_worker("train", {"run_dir": run_dir, "epochs": 2, "batch_size": 6, "device": "cpu", "config": TINY,
                                          "threads": 1, "auto": True}, d)
            self.assertEqual(rc, 0, ev[-1:])
            ep = [e for e in ev if e["event"] == "epoch"]
            self.assertEqual(len(ep), 2)
            self.assertTrue(os.path.isfile(ep[0]["preview"]))
            self.assertGreater([e for e in ev if e["event"] == "step"][0]["eta"], 0)
            out = os.path.join(d, "voz.surgevoice")
            rc, ev = run_worker("export", {"run_dir": run_dir, "name": "voz", "output": out, "consent": {"own_voice": True}}, d)
            self.assertEqual(rc, 0, ev[-1:])
            self.assertEqual(ev[-1]["best_epoch"], ep[-1]["best_epoch"])
            rc, ev = run_worker("inspect", {"model": out}, d)
            self.assertEqual(ev[-1]["range"], rep["range"])

            takes = []
            for i, f0 in enumerate((300.0, 320.0)):  # una pista con dos clips, una octava por encima de la voz
                p = os.path.join(d, "clip%d.wav" % i)
                audio_io.write_wav_float(p, np.concatenate((np.zeros(sr // 2, np.float32), voice(1.2, sr, f0, seed=i))), sr)
                takes.append(p)
            rc, ev = run_worker("pitch", {"model": out, "inputs": takes, "base_dir": BASE, "device": "cpu", "threads": 1}, d)
            self.assertEqual(rc, 0, ev[-1:])
            self.assertEqual((ev[-1]["auto"], ev[-1]["voice_range"]), (-12, rep["range"]))
            self.assertAlmostEqual(ev[-1]["take_range"]["mid"], 310, delta=12)
            self.assertIn(ev[-1]["auto_free"], (-13, -12))

            items = [{"input": p, "output": p + ".out.wav"} for p in takes]
            items.append({"input": takes[0], "output": takes[0] + ".clasico.wav", "mode": "classic", "transpose": 3})
            rc, ev = run_worker("convert", {"model": out, "items": items, "base_dir": BASE, "device": "cpu", "threads": 1,
                                            "index_rate": 0.4, "transpose": "auto", "out_sr": 48000}, d)
            self.assertEqual(rc, 0, ev[-1:])
            self.assertEqual([e["index"] for e in ev if e["event"] == "item"], [0, 1, 2])
            self.assertEqual([i["transpose"] for i in ev[-1]["items"]], [-12.0, -12.0, 3.0])
            prog = [e["value"] for e in ev if e["event"] == "progress"]
            self.assertEqual(prog, sorted(prog))
            for it in items[:2]:
                y, s = audio_io.read_wav(it["output"])
                self.assertEqual((s, len(y)), (48000, int(round((sr // 2 + int(1.2 * sr)) * 48000 / sr))))
                self.assertLess(db(y[: int(0.4 * s)]), -90)

    def test_model_without_range_keeps_the_key_and_says_so(self):
        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        with tempfile.TemporaryDirectory() as d:
            mp, p = os.path.join(d, "otra.pth"), os.path.join(d, "a.wav")
            with open(mp, "wb") as f:
                f.write(raw)
            audio_io.write_wav_float(p, voice(1.0, 44100, 300.0), 44100)
            req = {"model": mp, "input": p, "output": p + ".out.wav", "base_dir": BASE, "device": "cpu", "transpose": "auto"}
            rc, ev = run_worker("convert", req, d)
            self.assertEqual(rc, 0, ev[-1:])
            self.assertEqual(ev[-1]["transpose"], 0.0)
            self.assertTrue([e for e in ev if e["event"] == "notice"])
            rc, ev = run_worker("convert", dict(req, voice_range={"low": 120, "mid": 150, "high": 190}), d)
            self.assertEqual(ev[-1]["transpose"], -12.0)


if __name__ == "__main__":
    unittest.main()
