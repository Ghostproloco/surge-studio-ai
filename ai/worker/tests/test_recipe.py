"""Pruebas de cómo se entrena una voz desde la 1.18 (python -m unittest desde ai/worker): el tono unido de vocal a vocal, el detalle flojo de los
agudos y las funciones sin «aliasing»; y de que las voces de antes siguen sonando igual. Solo audio sintético."""
import io
import os
import sys
import tempfile
import unittest
from unittest import mock

import numpy as np
import torch
import torch.nn.functional as F

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

from surge_voice import audio_io, manner, mel, pipeline, surgevoice, synth, trainer  # noqa: E402
from surge_voice import natural as nat  # noqa: E402
from test_natural import SalienceRmvpe  # noqa: E402
from test_train import fake_dataset, run_worker, tiny_req, voice  # noqa: E402
from test_voice import CFG_SMALL, FakeHubert, make_rvc_ckpt  # noqa: E402

SR = 16000


def small(**more):
    _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
    return synth.load_rvc_model(dict(torch.load(io.BytesIO(raw), weights_only=True), **more))[0]


class BridgeTest(unittest.TestCase):
    def test_straight_line_from_vowel_to_vowel(self):
        f = np.array([0, 0, 100, 110, 0, 0, 0, 150, 140, 0], np.float32)
        g = nat.bridge(f)
        self.assertTrue(np.allclose(g, [100, 100, 100, 110, 120, 130, 140, 150, 140, 140]))
        self.assertEqual(g.dtype, np.float32)
        self.assertEqual(f[4], 0)  # la de entrada no se toca

    def test_without_voice_nothing_is_invented(self):
        self.assertFalse(nat.bridge(np.zeros(20)).any())
        self.assertEqual(len(nat.bridge(np.zeros(0))), 0)


class CleanTest(unittest.TestCase):
    def test_less_noise_that_does_not_follow_the_voice(self):
        """Un tono de 5300 Hz a 40 kHz: sus armónicos altos no caben y vuelven como tonos que no son múltiplos suyos."""
        n, tone = 8000, 5300.0
        x = torch.sin(2 * np.pi * tone * torch.arange(n, dtype=torch.float64) / 40000)[None, None]

        def stray(y):
            p = np.abs(np.fft.rfft(y[0, 0, 1000:7000].numpy() * np.blackman(6000))) ** 2
            f = np.arange(len(p)) * 40000 / 6000
            return 10 * np.log10(p[np.abs(f - np.round(f / tone) * tone) > 60].sum() / p.sum())

        self.assertLess(stray(synth.clean_lrelu(x, 0.1)), stray(F.leaky_relu(x, 0.1)) - 8)

    def test_slow_waves_come_out_the_same(self):
        x = torch.sin(2 * np.pi * 200 * torch.arange(4000) / 40000)[None, None].repeat(1, 3, 1)
        a, b = synth.clean_lrelu(x, 0.1), F.leaky_relu(x, 0.1)
        self.assertEqual(a.shape, b.shape)
        self.assertLess(float((a - b)[..., 20:-20].abs().max()), 0.02)

    def test_derivative(self):
        x = torch.randn(2, 3, 17, dtype=torch.float64, requires_grad=True)
        self.assertTrue(torch.autograd.gradcheck(lambda v: synth.clean_lrelu(v, 0.1), x))

    def test_in_parts_is_the_same_voice_and_it_learns(self):
        torch.manual_seed(0)
        g = synth.Generator(16, "1", [3, 7, 11], [[1, 3, 5]] * 3, [10, 10, 2, 2], 32, [16, 16, 4, 4], 8, sr=40000)
        x, cond, f0 = torch.randn(1, 16, 137), torch.randn(1, 8, 1), torch.linspace(120, 340, 137)[None]
        out = {}
        for k in (0, 2):
            g.clean = k
            with torch.no_grad():
                torch.manual_seed(1)
                out[k] = g(x, f0, cond)
                torch.manual_seed(1)
                parts = g.by_parts(x, f0, cond, 40)
            self.assertLess(float((out[k] - parts).abs().max()), 2e-5 * float(out[k].abs().max()) + 1e-6)
        self.assertGreater(float((out[0] - out[2]).abs().max()), 1e-6)
        g(x, f0, cond).pow(2).sum().backward()
        self.assertGreater(float(g.resblocks[-1].convs1[0].weight.grad.abs().sum()), 0)


class ConversionTest(unittest.TestCase):
    def take(self):
        t = np.arange(SR * 2) / SR
        x = (np.sin(2 * np.pi * 150 * t) * 0.2).astype(np.float32)
        x[int(0.8 * SR) : int(1.1 * SR)] = np.random.RandomState(0).randn(int(0.3 * SR)) * 1e-6  # consonante sorda
        return x

    def seen(self, model):
        """Lo que recibe la red (tono de la fuente) y lo que reciben la protección y las consonantes de verdad."""
        conv, got = pipeline.Converter(FakeHubert(), SalienceRmvpe()), {}
        infer, soft, real = model.infer, nat.soft_protect, nat.real_consonants
        model.infer = lambda fe, n, p, pf, *a: got.update(coarse=p[0].numpy(), net=pf[0].numpy()) or infer(fe, n, p, pf, *a)
        with mock.patch.object(nat, "soft_protect", lambda f, *a: got.update(protect=f.copy()) or soft(f, *a)), \
                mock.patch.object(nat, "real_consonants", lambda y, s, r, f, *a: got.update(real=f.copy()) or real(y, s, r, f, *a)):
            y = conv.convert(self.take(), SR, model, "v2", SR, natural={"wobble": 0.0})
        return got, y

    def test_unvoiced_places_are_remembered(self):
        got, y = self.seen(small(line=True))
        self.assertTrue((got["net"] > 140).all())  # la fuente ya no cae a cero
        self.assertGreater(got["coarse"].min(), 1)
        for k in ("protect", "real"):  # pero se sigue sabiendo dónde no había voz
            self.assertGreater(int((got[k] == 0).sum()), 15, k)
        self.assertTrue(np.isfinite(y).all())

    def test_voices_from_before_are_not_touched(self):
        """Las que no llevan nada apuntado, y las que traen basura, se convierten como siempre: con ceros y con la función normal."""
        ref = None
        for more in ({}, {"line": None, "clean": None}, {"line": "si", "clean": "mucho"}, {"line": 1, "clean": -3}, {"clean": [2]}):
            m = small(**more)
            self.assertEqual((m.line, m.dec.clean), (False, 0), more)
            got, y = self.seen(m)
            self.assertGreater(int((got["net"] == 0).sum()), 15)
            ref = y if ref is None else ref
            self.assertTrue(np.array_equal(ref, y))
        self.assertFalse(np.array_equal(ref, self.seen(small(line=True))[1]))
        self.assertFalse(np.array_equal(ref, self.seen(small(clean=2))[1]))


class SmallJudge(torch.nn.Module):
    """Hace de discriminador: el de verdad ocupa más de 1 GB al entrenar, y aquí no se mira lo que dice."""

    def __init__(self):
        super().__init__()
        self.a, self.b = torch.nn.Conv1d(1, 4, 15, 4), torch.nn.Conv1d(4, 1, 5)

    def forward(self, y, y_hat):
        out = [(self.b(h), [h]) for h in (torch.tanh(self.a(v)) for v in (y, y_hat))]
        return [out[0][0]], [out[1][0]], [out[0][1]], [out[1][1]]


class TrainingTest(unittest.TestCase):
    QUIET = lambda *a: None  # noqa: E731

    def setUp(self):
        judge = mock.patch.object(trainer, "MultiPeriodDiscriminator", SmallJudge)
        judge.start()
        self.addCleanup(judge.stop)

    def gap(self, d):
        """Una consonante sorda en medio de cada trozo del dataset."""
        folder = os.path.join(d, "dataset", "2b_f0nsf")
        for n in os.listdir(folder):
            f = np.load(os.path.join(folder, n))
            f[50:62] = 0
            np.save(os.path.join(folder, n), f)

    def run_it(self, d, **kw):
        steps = []
        trainer.run(tiny_req(d, natural=True, **kw), lambda e, E, b, n, g, ls, s: steps.append({k: v for k, v in ls.items() if k != "eta"}), self.QUIET)
        return steps, torch.load(os.path.join(d, "checkpoints", "latest.pt"), weights_only=True)

    def test_line_only_in_memory(self):
        with tempfile.TemporaryDirectory() as d:
            ids = fake_dataset(d, n_items=1, n_val=0)
            self.gap(d)
            ds = os.path.join(d, "dataset")
            old, new = trainer.Data(ds, 400).item(ids[0]), trainer.Data(ds, 400, True).item(ids[0])
            self.assertEqual(int((old[3] == 0).sum()), 12)
            self.assertTrue(np.allclose(new[3], old[3][0]))
            self.assertEqual(len(set(new[2])), 1)
            audio_io.write_wav_float(os.path.join(ds, "1_16k", ids[0] + ".wav"), voice(1.2, SR), SR)
            self.assertEqual(int((manner.takes_of(ds, ids)[0]["f0"][:120] == 0).sum()), 12)  # la manera de cantar se mide con los ceros de siempre

    def test_half_done_training_from_before_goes_on_as_it_was(self):
        """Un punto de control sin receta apuntada (1.17 o anterior) sigue exactamente igual que si no se hubiera cambiado nada."""
        torch.set_num_threads(1)
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            for d in (a, b):
                fake_dataset(d, n_items=5)
                self.gap(d)
            whole, _ = self.run_it(a, epochs=2, recipe=trainer.BEFORE)
            first, ck = self.run_it(b, epochs=1, recipe=trainer.BEFORE)
            self.assertEqual(ck.pop("recipe"), trainer.BEFORE)
            torch.save(ck, os.path.join(b, "checkpoints", "latest.pt"))
            rest, ck = self.run_it(b, epochs=2, resume=True)
            self.assertEqual(whole, first + rest)
            self.assertEqual(ck["recipe"], trainer.BEFORE)

    def test_new_training_says_how_it_was_made(self):
        torch.set_num_threads(1)
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            for d in (a, b):
                fake_dataset(d, n_items=5)
                self.gap(d)
            new, ck = self.run_it(a, epochs=1)
            self.assertEqual(ck["recipe"], trainer.RECIPE)
            self.assertEqual(trainer.load_best(a)["recipe"], trainer.RECIPE)
            self.assertNotEqual(new, self.run_it(b, epochs=1, recipe=trainer.BEFORE)[0])
            for d, want in ((a, {k: v for k, v in trainer.RECIPE.items() if k != "fine" and v}), (b, {})):
                out = os.path.join(d, "voz.surgevoice")
                rc, ev = run_worker("export", {"run_dir": d, "name": "Voz", "output": out, "export_dir": os.path.join(d, "export")}, d)
                self.assertEqual(rc, 0, ev[-1:])
                rvc = surgevoice.read_manifest(out)["rvc"]
                self.assertEqual({k: rvc[k] for k in ("line", "clean") if k in rvc}, want)
                for ckpt in (surgevoice.read_surgevoice(out)[0], torch.load(ev[-1]["pth"], weights_only=True)):
                    m = synth.load_rvc_model(ckpt)[0]
                    self.assertEqual((m.line, m.dec.clean), (want.get("line", False), want.get("clean", 0)))


class FineTest(unittest.TestCase):
    def test_quiet_detail_counts_only_when_asked(self):
        n = torch.arange(20000) / 40000
        loud = torch.sin(2 * np.pi * 300 * n)[None] * 0.3
        a, b = (loud + torch.randn(1, 20000, generator=torch.Generator().manual_seed(0)) * k for k in (2e-6, 2e-5))
        args = 40000, 2048, 125, 400, 2048
        apart = lambda **kw: float((mel.mel_spectrogram(a, *args, **kw) - mel.mel_spectrogram(b, *args, **kw))[0, 60:].abs().mean())
        self.assertGreater(apart(floor=mel.FINE), 1.7 * apart())
        self.assertTrue(torch.equal(mel.mel_spectrogram(a, *args), mel.mel_spectrogram(a, *args, floor=(1e-6, 1e-5))))


if __name__ == "__main__":
    unittest.main()
