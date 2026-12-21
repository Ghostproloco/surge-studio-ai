"""Pruebas de la separacion de pistas (python -m unittest desde ai/worker).

Usan un HTDemucs diminuto con pesos al azar guardado con el mismo formato que
los modelos oficiales (klass, args, kwargs, state): prueban la carga segura,
el troceado con solapamiento y la orden 'separate' de punta a punta. La
calidad real de la separacion solo se comprueba si SURGE_STEMS_MODEL apunta
al modelo oficial descargado.
"""
import io
import json
import os
import pickle
import sys
import tempfile
import types
import unittest
import warnings
from fractions import Fraction

import numpy as np
import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

from surge_voice import safe_load, stems  # noqa: E402
from surge_voice.audio_io import read_wav, write_wav_float  # noqa: E402
from surge_voice.demucs import htdemucs  # noqa: E402

warnings.filterwarnings("ignore")
OFFICIAL = os.environ.get("SURGE_STEMS_MODEL", "")


def tiny_kwargs():
    return dict(sources=["drums", "bass", "other", "vocals"], channels=8, depth=4, t_layers=1, t_heads=2,
                segment=Fraction(39, 10), bottom_channels=0)


def save_as_official(path, model, kwargs, klass=htdemucs.HTDemucs, module="demucs.htdemucs"):
    """Guarda como lo hace demucs (la clase queda referida como demucs.htdemucs)."""
    fake_pkg = types.ModuleType("demucs")
    fake_mod = types.ModuleType(module)
    setattr(fake_mod, klass.__name__, klass)
    old_mod = klass.__module__
    saved = {k: sys.modules.get(k) for k in ("demucs", module)}
    sys.modules["demucs"] = fake_pkg
    sys.modules[module] = fake_mod
    klass.__module__ = module
    try:
        torch.save({"klass": klass, "args": [], "kwargs": kwargs, "state": model.state_dict(),
                    "training_args": {"lr": 3e-4}}, path)
    finally:
        klass.__module__ = old_mod
        for k, v in saved.items():
            if v is None:
                sys.modules.pop(k, None)
            else:
                sys.modules[k] = v


class Identity(torch.nn.Module):
    """Modelo falso: una sola fuente igual a la entrada (para el troceado)."""
    sources = ["todo"]
    samplerate = 44100
    segment = Fraction(1, 2)

    def forward(self, x):
        return x[:, None]


class StemsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        torch.manual_seed(0)
        cls.tmp = tempfile.mkdtemp()
        cls.kwargs = tiny_kwargs()
        cls.model = htdemucs.HTDemucs(**cls.kwargs).eval()
        cls.ckpt = os.path.join(cls.tmp, "tiny.th")
        save_as_official(cls.ckpt, cls.model, cls.kwargs)
        cls.sha = safe_load.sha256_file(cls.ckpt)

    def test_carga_segura_igual_que_el_original(self):
        m = stems.load_model(self.ckpt, self.sha)
        x = torch.randn(1, 2, int(44100 * 3.9))
        with torch.no_grad():
            a, b = self.model(x), m(x)
        self.assertTrue(torch.allclose(a, b, atol=1e-6))
        self.assertEqual(m.sources, ["drums", "bass", "other", "vocals"])

    def test_rechaza_huella_y_clases_no_permitidas(self):
        with self.assertRaises(ValueError):
            stems.load_model(self.ckpt, "0" * 64)
        # Un archivo que pide otra clase: nunca se importa ni se ejecuta.
        trap = os.path.join(self.tmp, "trap.txt")

        class Trap:
            def __reduce__(self):
                return (os.system, ("echo NO-DEBE-EJECUTARSE > %s" % trap,))

        # Nombre de clase oficial pero con un argumento que intenta ejecutar una orden.
        bad = os.path.join(self.tmp, "bad.th")
        save_as_official(bad, self.model, dict(self.kwargs, extra=Trap()))
        with self.assertRaises(ValueError):
            safe_load.load_pinned_demucs(bad, safe_load.sha256_file(bad), {("demucs.htdemucs", "HTDemucs")})
        self.assertFalse(os.path.exists(trap))
        # Otra clase (aunque sea la misma de este programa con otro nombre): rechazada.
        other = os.path.join(self.tmp, "other.th")
        torch.save({"klass": htdemucs.HTDemucs, "args": [], "kwargs": self.kwargs, "state": self.model.state_dict()}, other)
        with self.assertRaises(ValueError):
            safe_load.load_pinned_demucs(other, safe_load.sha256_file(other), {("demucs.htdemucs", "HTDemucs")})

    def test_troceado_con_solapamiento_reconstruye(self):
        x = np.random.default_rng(1).standard_normal((2, 44100 * 3 + 123)).astype(np.float32)
        steps = []
        y = stems.apply_model(Identity(), x, progress=steps.append)
        self.assertEqual(y.shape, (1, 2, x.shape[1]))
        self.assertLess(float(np.abs(y[0] - x).max()), 1e-5)
        self.assertAlmostEqual(steps[-1], 1.0)
        self.assertTrue(all(b >= a for a, b in zip(steps, steps[1:])))

    def test_separa_mono_a_48k_con_la_misma_duracion(self):
        m = stems.load_model(self.ckpt, self.sha)
        x = (0.3 * np.sin(2 * np.pi * 220 * np.arange(48000 * 2) / 48000)).astype(np.float32)[None]
        res = stems.separate(m, x, 48000)
        self.assertEqual(sorted(res), ["bass", "drums", "other", "vocals"])
        for v in res.values():
            self.assertEqual(v.shape, (1, x.shape[1]))
            self.assertTrue(np.isfinite(v).all())

    def test_orden_separate_de_punta_a_punta(self):
        import voice_worker

        spec = dict(stems.MODELS["htdemucs"])
        model_dir = os.path.join(self.tmp, "modelos")
        os.makedirs(model_dir, exist_ok=True)
        target = os.path.join(model_dir, spec["file"])
        with open(self.ckpt, "rb") as a, open(target, "wb") as b:
            b.write(a.read())
        old = stems.MODELS["htdemucs"]
        stems.MODELS["htdemucs"] = dict(spec, sha256=self.sha, size=os.path.getsize(target), url="http://0.0.0.0/no")
        inp = os.path.join(self.tmp, "mezcla.wav")
        t = np.arange(48000 * 2) / 48000
        write_wav_float(inp, np.stack([np.sin(2 * np.pi * 110 * t), np.sin(2 * np.pi * 330 * t)], 1) * 0.2, 48000)
        events = []
        old_emit = voice_worker.emit
        voice_worker.emit = lambda **kw: events.append(kw)
        try:
            for mode, n in (("4", 4), ("2", 2)):
                events.clear()
                out = os.path.join(self.tmp, "stems" + mode)
                voice_worker.cmd_separate({"input": inp, "out_dir": out, "base_name": "Cancion", "mode": mode,
                                           "model_dir": model_dir, "device": "cpu"})
                res = [e for e in events if e.get("event") == "result"]
                self.assertEqual(len(res), 1)
                st = res[0]["stems"]
                self.assertEqual(len(st), n)
                self.assertEqual(st[0]["label"], "Voz")
                for s in st:
                    y, sr = read_wav(s["path"])
                    self.assertEqual(sr, 48000)
                    self.assertEqual(y.shape, (48000 * 2, 2))
                if mode == "2":
                    self.assertEqual(st[1]["label"], "Acompanamiento")
        finally:
            voice_worker.emit = old_emit
            stems.MODELS["htdemucs"] = old

    @unittest.skipUnless(OFFICIAL and os.path.isfile(OFFICIAL), "SURGE_STEMS_MODEL no apunta al modelo oficial")
    def test_modelo_oficial_separa_voz_y_bajo(self):
        m = stems.load_model(OFFICIAL, stems.MODELS["htdemucs"]["sha256"])
        sr = 44100
        t = np.arange(sr * 8) / sr
        # "Voz": vocal con vibrato y formantes; "bajo": nota grave con armonicos.
        f0 = 220 * (1 + 0.012 * np.sin(2 * np.pi * 5.5 * t))
        ph = 2 * np.pi * np.cumsum(f0) / sr
        voice = sum((1 + 2 * np.exp(-((k * 220 - 700) / 150) ** 2)) * np.sin(k * ph) / k ** 1.5 for k in range(1, 20))
        voice *= 0.15 * (np.sin(2 * np.pi * 0.5 * t) > -0.3)
        bass = 0.3 * sum(np.sin(2 * np.pi * 55 * k * t) / k ** 2 for k in range(1, 6))
        mix = np.stack([voice + bass, voice + bass]).astype(np.float32)
        res = stems.separate(m, mix, sr)

        def snr(est, ref):
            return 10 * np.log10(np.sum(ref ** 2) / np.sum((est - ref) ** 2))

        sv, sb = snr(res["vocals"][0], voice), snr(res["bass"][0], bass)
        print("  [info] modelo oficial: voz %.1f dB, bajo %.1f dB" % (sv, sb))
        self.assertGreater(sv, 6.0)
        self.assertGreater(sb, 6.0)


if __name__ == "__main__":
    unittest.main()
