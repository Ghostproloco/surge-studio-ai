"""Pruebas del repaso de la voz separada (surge_voice/mend.py) con voces sinteticas (python -m unittest desde ai/worker)."""
import os
import sys
import unittest

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")  # con mas hilos, las matrices pequenas van mucho mas lentas

import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

import senales_auto as sa  # noqa: E402
from surge_voice import clean, mend  # noqa: E402

SR = 44100


def bandas(x):
    """Energia de cada trama y frecuencia, en dB."""
    Z = clean.Frames(SR).forward(x)
    return 10 * np.log10(Z.real ** 2 + Z.imag ** 2 + 1e-9)


class RepasoTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        r = np.random.RandomState(0)
        cls.v, cls.partes = sa.voz(8, SR, tono=195, semilla=1)
        soplo = 0.05 * r.normal(size=len(cls.v)) * np.abs(cls.v) / np.abs(cls.v).max()  # agudos: los de mentira casi no llevan
        cls.v = (cls.v + soplo).astype(np.float32)
        cls.fr = clean.Frames(SR)
        cls.hz = np.arange(cls.fr.n // 2 + 1) * SR / cls.fr.n
        cls.platos = (0.05 * r.normal(size=len(cls.v)) * (np.sin(2 * np.pi * 4 * np.arange(len(cls.v)) / SR) > 0)).astype(np.float32)

    def con_agujeros(self, x, cuantos=0.4, desde=5000.0, semilla=2):
        """Lo que hace una red cuando duda: apaga del todo cachos sueltos de los agudos."""
        Z = self.fr.forward(x)
        r = np.random.RandomState(semilla)
        mal = np.kron(r.rand(len(Z) // 4 + 1, len(self.hz) // 8 + 1) < cuantos, np.ones((4, 8), bool))[: len(Z), : len(self.hz)]
        return self.fr.inverse(np.where(mal & (self.hz > desde), 0, Z).astype(np.complex64), len(x))

    def error(self, y, desde=6000.0):
        """Diferencia media con la voz, en dB, en los agudos y donde canta."""
        a, b = bandas(self.v), bandas(y)
        canta = a.max(axis=1) > a.max() - 35
        return np.abs(a - b)[canta][:, self.hz > desde].mean()

    def test_una_voz_que_ya_estaba_bien_no_se_toca(self):
        self.assertLess(np.abs(mend.mend(self.v, self.v, self.v, SR) - self.v).max(), 1e-5)

    def test_lo_que_apaga_la_segunda_red_se_recupera_de_la_primera(self):
        d = self.con_agujeros(self.v)
        y = mend.mend(self.v, self.v, d, SR)
        self.assertGreater(self.error(d), 6.0, "la prueba necesita agujeros")
        self.assertLess(self.error(y), 0.4 * self.error(d))

    def test_lo_que_borra_la_primera_se_rellena_sin_que_suene(self):
        x = self.v + self.platos
        v = self.con_agujeros(self.v)
        y = mend.mend(x, v, v, SR)
        self.assertLess(self.error(y), 0.75 * self.error(v))
        self.assertLess(self.error(y, 0.0) - self.error(v, 0.0), 0.0)
        self.assertGreater(sa.si_sdr(y, self.v), 20.0)
        # Donde nadie canta no aparece nada.
        calla = np.ones(len(y), bool)
        for a, b in self.partes:
            calla[int((a - 0.1) * SR) : int((b + 0.1) * SR)] = False
        self.assertLess(np.abs(y[calla]).max(), np.abs(v[calla]).max() + 1e-3)

    def test_la_cola_de_la_reverb_sigue_fuera(self):
        r = np.random.RandomState(3)
        fin = int(self.partes[0][1] * SR)
        cola = np.zeros(len(self.v), np.float32)
        n = int(0.4 * SR)
        cola[fin : fin + n] = 0.02 * r.normal(size=n) * np.exp(-np.arange(n) / (0.15 * SR))
        y = mend.mend(self.v + cola, self.v + cola, self.v, SR)
        s = slice(fin + int(0.05 * SR), fin + n)
        self.assertLess(20 * np.log10(np.std(y[s]) / np.std(cola[s])), -15.0)

    def test_se_sabe_donde_ha_salido_mal(self):
        """Cuanto mas la tapaba lo que se le ha quitado, mas error se espera; donde calla no dice nada."""
        media = lambda m: np.nanmean(mend.hurt(self.v + m, self.v, SR))
        n = [media(g * self.platos) for g in (0.01, 0.1, 1.0, 5.0)]
        self.assertEqual(n, sorted(n))
        self.assertGreater(n[-1], n[0] + 3)
        h = mend.hurt(self.v + self.platos, self.v, SR)
        self.assertEqual(len(h), int(np.ceil(len(self.v) / SR / mend.STEP)))
        a, b = self.partes[0]
        self.assertTrue(np.isfinite(h[int((a + 0.2) / 0.05) : int((b - 0.2) / 0.05)]).mean() > 0.8)
        self.assertTrue(np.isnan(h[: int((a - 0.15) / 0.05)]).all())
        # Tapada solo al final: el principio sale mejor.
        medio = len(self.v) // 2
        h = mend.hurt(self.v + np.where(np.arange(len(self.v)) > medio, 5.0, 0.0).astype(np.float32) * self.platos, self.v, SR)
        self.assertGreater(np.nanmean(h[len(h) // 2 + 1 :]), np.nanmean(h[: len(h) // 2 - 1]) + 2)


if __name__ == "__main__":
    unittest.main()
