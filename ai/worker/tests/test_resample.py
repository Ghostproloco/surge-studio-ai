"""Cambio de frecuencia: nivel plano, sin tonos falsos y sin retraso."""
import unittest

import numpy as np

from surge_voice.resample import resample


def rest(hz, a, b):
    """(nivel en dB, lo que sobra al quitar el tono en su sitio exacto)."""
    y = resample(0.5 * np.sin(2 * np.pi * hz * np.arange(a) / a + 0.3), a, b).astype(np.float64)
    s = np.sin(2 * np.pi * hz * np.arange(len(y)) / b + 0.3)
    m = slice(len(y) // 4, len(y) * 3 // 4)
    g = (y[m] @ s[m]) / (s[m] @ s[m])
    return 20 * np.log10(abs(g) / 0.5), 10 * np.log10(np.mean((y[m] - g * s[m]) ** 2) / np.mean((g * s[m]) ** 2) + 1e-30)


class ResampleTest(unittest.TestCase):
    def test_deja_los_agudos_como_estaban(self):
        for a, b in ((40000, 48000), (48000, 40000), (44100, 48000), (48000, 44100), (44100, 40000), (48000, 16000)):
            top = min(a, b) / 2 * 0.90
            for hz in (100.0, 1000.0, top * 0.7, top):
                level, extra = rest(hz, a, b)
                self.assertLess(abs(level), 0.01, (a, b, hz))
                self.assertLess(extra, -95, (a, b, hz))

    def test_quita_lo_que_no_cabe(self):
        x = 0.5 * np.sin(2 * np.pi * 21000 * np.arange(48000) / 48000)
        self.assertLess(np.abs(resample(x, 48000, 40000)[2000:-2000]).max(), 1e-5)

    def test_duracion_y_canales(self):
        x = np.random.default_rng(1).normal(size=(2, 44100)).astype(np.float32)
        y = resample(x, 44100, 48000)
        self.assertEqual((y.shape, y.dtype), ((2, 48000), np.float32))
        self.assertTrue(np.array_equal(resample(x, 48000, 48000), x))
        self.assertTrue(np.allclose(resample(x[1], 44100, 48000), y[1], atol=1e-6))


if __name__ == "__main__":
    unittest.main()
