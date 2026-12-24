"""Pruebas del separador de voz (surge_voice/roformer.py) con redes diminutas (python -m unittest desde ai/worker)."""
import os
import sys
import tempfile
import unittest

import numpy as np
import torch

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from surge_voice import roformer as rf  # noqa: E402

CHICA = {"dim": 16, "depth": 1, "heads": 2, "dim_head": 8, "mask_depth": 1, "bands": 60}


class Pasa(torch.nn.Module):
    """Red de mentira: devuelve lo que entra, o cuenta los trozos."""

    def __init__(self, f=lambda x: x):
        super().__init__()
        self.f, self.trozos = f, 0

    def forward(self, x):
        self.trozos += 1
        return self.f(x)


class RedTest(unittest.TestCase):
    def test_la_mascara_de_unos_devuelve_la_cancion(self):
        """Con todas las bandas dejando pasar todo, la voz es la cancion: ninguna frecuencia se pierde ni se cuenta dos veces."""
        net = rf.build(CHICA)
        uno = lambda x: torch.stack([torch.ones(*x.shape[:2], len(net.index)), torch.zeros(*x.shape[:2], len(net.index))], dim=-1).flatten(-2)
        net.mask_estimators[0].forward = uno
        x = torch.randn(1, 2, 44100) * 0.1
        with torch.inference_mode():
            self.assertLess(float((net(x) - x).abs().max()), 1e-4)

    def test_los_canales_no_se_mezclan_en_la_mascara(self):
        net = rf.build(CHICA)
        x = torch.zeros(1, 2, 44100)
        x[0, 0] = torch.randn(44100) * 0.1
        with torch.inference_mode():
            y = net(x)
        self.assertEqual(float(y[0, 1].abs().max()), 0.0)
        self.assertGreater(float(y[0, 0].abs().max()), 0.0)

    def test_guardar_y_abrir(self):
        with tempfile.TemporaryDirectory() as d:
            net = rf.build(CHICA)
            state = dict(net.state_dict())
            state["layers.0.0.layers.0.0.rotary_embed.freqs"] = torch.ones(4)  # viene en el original y aqui se calcula
            orig = os.path.join(d, "original.ckpt")
            torch.save({"state_dict": state}, orig)
            self.assertFalse(rf.ready(d, "voz"))
            rf.prepare(orig, d, "voz", CHICA)
            self.assertTrue(rf.ready(d, "voz"))
            self.assertFalse(rf.ready(d, "seca"))
            otra = rf.load(d, "voz", CHICA)
            x = torch.randn(1, 2, 44100) * 0.1
            with torch.inference_mode():
                self.assertLess(float((otra(x) - net(x)).abs().max()), 2e-3)  # la mitad de decimales
            with open(rf.path_of(d, "voz"), "ab") as f:  # a medias o cambiado: hay que bajarlo otra vez
                f.write(b"x")
            self.assertFalse(rf.ready(d, "voz"))

    def test_unos_pesos_de_otra_red_no_entran(self):
        with tempfile.TemporaryDirectory() as d:
            orig = os.path.join(d, "original.ckpt")
            torch.save(rf.build(dict(CHICA, dim=8)).state_dict(), orig)
            with self.assertRaisesRegex(ValueError, "no encajan"):
                rf.prepare(orig, d, "voz", CHICA)
            self.assertFalse(rf.ready(d, "voz"))

    def test_un_archivo_con_codigo_no_se_abre(self):
        class Malo:
            def __reduce__(self):
                return os.system, ("echo no",)

        with tempfile.TemporaryDirectory() as d:
            orig = os.path.join(d, "malo.ckpt")
            torch.save({"state_dict": Malo()}, orig)
            with self.assertRaises(Exception):
                rf.prepare(orig, d, "voz", CHICA)


class TrozosTest(unittest.TestCase):
    def test_los_trozos_cubren_todo_y_ninguno_se_sale(self):
        paso = int(rf.CHUNK * 0.75)
        for n in (1000, rf.CHUNK, rf.CHUNK + 1, rf.CHUNK + paso, 3 * rf.CHUNK + 777):
            s = rf.chunks(n, paso)
            self.assertEqual(s[0], 0)
            self.assertGreaterEqual(s[-1] + rf.CHUNK, n)
            if n > rf.CHUNK:
                self.assertEqual(s[-1], n - rf.CHUNK)
            self.assertTrue(all(0 < b - a <= paso for a, b in zip(s[:-1], s[1:])))

    def test_unir_los_trozos_no_cambia_nada(self):
        r = np.random.RandomState(0)
        for n in (5000, rf.CHUNK - 3, int(2.4 * rf.CHUNK)):
            for overlap in (0.0, 0.25, 0.5):
                x, visto = (r.standard_normal((2, n)) * 0.1).astype(np.float32), []
                y = rf.apply(Pasa(), x, overlap=overlap, progress=visto.append)
                self.assertLess(np.abs(y - x).max(), 1e-5)
                self.assertEqual(visto[-1], 1.0)

    def test_mono_y_otra_frecuencia(self):
        t = np.arange(48000) / 48000
        x = (0.3 * np.sin(2 * np.pi * 440 * t)).astype(np.float32)[None]
        y = rf.separate(Pasa(lambda x: 0.5 * x), x, 48000)
        self.assertEqual(y.shape, (2, 48000))
        self.assertLess(np.abs(y[0, 2000:-2000] - 0.5 * x[0, 2000:-2000]).max(), 1e-3)


if __name__ == "__main__":
    unittest.main()
