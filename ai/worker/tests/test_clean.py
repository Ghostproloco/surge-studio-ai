"""Pruebas del analisis y la limpieza de la voz automatica (python -m unittest desde ai/worker).

Las senales son sinteticas y se sabe exactamente que se le ha sumado a la voz, asi que se mide contra la verdad.
Las de HTDemucs de verdad solo corren si SURGE_STEMS_MODEL apunta al modelo oficial."""
import os
import struct
import sys
import tempfile
import unittest
from unittest import mock

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")  # con mas hilos, las matrices pequenas van mucho mas lentas

import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

import senales_auto as sa  # noqa: E402
from surge_voice import clean  # noqa: E402
from surge_voice.wavstream import WavError, WavReader, WavWriter, wav_info  # noqa: E402

SR = 24000
STEMS = os.environ.get("SURGE_STEMS_MODEL", "")


def guarda(path, x, sr=SR):
    x = np.atleast_2d(x)
    with WavWriter(path, sr, x.shape[0]) as w:
        w.write(x.T)
    return path


def crudo(path, tag, ch, sr, bits, data, riff=b"RIFF", tam=None, extra=b"", ext=False):
    """WAV escrito a mano, para probar cabeceras raras."""
    fr = ch * bits // 8
    fmt = struct.pack("<HHIIHH", 0xFFFE if ext else tag, ch, sr, sr * fr, fr, bits)
    if ext:
        fmt += struct.pack("<HHI", 22, bits, 0) + struct.pack("<H", tag) + b"\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71"
    with open(path, "wb") as f:
        f.write(riff + struct.pack("<I", 0xFFFFFFFF if riff == b"RF64" else 36 + len(data)) + b"WAVE" + extra)
        f.write(b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data) if tam is None else tam) + data)
    return path


class Temporal(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = t.name

    def p(self, name):
        return os.path.join(self.d, name)


class WavTest(Temporal):
    def test_todos_los_formatos_dan_lo_mismo(self):
        x = np.random.RandomState(0).uniform(-0.9, 0.9, (1000, 2))
        b24 = (np.rint(x * 8388607).astype("<i4").reshape(-1).view(np.uint8).reshape(-1, 4)[:, :3]).tobytes()
        casos = [(1, 8, (np.rint(x * 127) + 128).astype(np.uint8).tobytes(), 0.012), (1, 16, np.rint(x * 32767).astype("<i2").tobytes(), 1e-4),
                 (1, 24, b24, 1e-6), (1, 32, np.rint(x * 2147483000).astype("<i4").tobytes(), 1e-6), (3, 32, x.astype("<f4").tobytes(), 1e-7),
                 (3, 64, x.astype("<f8").tobytes(), 1e-7)]
        for tag, bits, data, tol in casos:
            for ext in (False, True):
                with self.subTest(bits=bits, tag=tag, ext=ext), WavReader(crudo(self.p("a.wav"), tag, 2, 44100, bits, data, ext=ext)) as r:
                    self.assertEqual((r.sr, r.channels, r.frames), (44100, 2, 1000))
                    self.assertLess(np.abs(r.read(0, 5000) - x).max(), tol)
                    self.assertTrue(np.array_equal(r.read(300, 50), r.read(0, 1000)[300:350]))

    def test_cabeceras_sin_tamano_y_rf64(self):
        data = np.zeros(4000, "<i2").tobytes()
        for tam in (0, 0xFFFFFFFF, 10 ** 9):
            self.assertEqual(wav_info(crudo(self.p("b.wav"), 1, 1, 8000, 16, data, tam=tam))["frames"], 4000)
        ds64 = b"ds64" + struct.pack("<IQQQI", 28, len(data) + 80, len(data), 4000, 0)
        self.assertEqual(wav_info(crudo(self.p("c.wav"), 1, 1, 8000, 16, data, riff=b"RF64", tam=0xFFFFFFFF, extra=ds64))["frames"], 4000)

    def test_archivos_que_no_valen(self):
        with open(self.p("no.wav"), "w") as f:
            f.write("esto no es audio, es texto")
        for path in (self.p("no.wav"), crudo(self.p("adpcm.wav"), 2, 1, 8000, 4, b"\x00" * 100)):
            with self.assertRaises(WavError):
                WavReader(path)
        with open(self.p("nan.wav"), "wb"):
            pass
        with self.assertRaises(WavError):
            WavReader(self.p("nan.wav"))
        x = np.array([0.5, np.nan, np.inf, -0.5], "<f4")
        with WavReader(crudo(self.p("nan.wav"), 3, 1, 8000, 32, x.tobytes())) as r:
            self.assertTrue(np.array_equal(r.read(0, 4)[:, 0], np.array([0.5, 0, 0, -0.5], np.float32)))

    def test_un_archivo_a_medias_es_valido_y_se_puede_seguir(self):
        x = np.random.RandomState(1).uniform(-0.5, 0.5, 9000).astype(np.float32)
        w = WavWriter(self.p("d.wav"), SR)
        w.write(x[:4000])
        w.sync()
        self.assertEqual(wav_info(self.p("d.wav"))["frames"], 4000)
        w.write(x[4000:6000])
        w._f.flush()  # corte brusco: hay 6000 muestras escritas, pero solo 4000 confirmadas
        w._f.close()
        self.assertEqual(wav_info(self.p("d.wav"))["frames"], 4000)
        with WavWriter(self.p("d.wav"), SR, resume_frames=4000) as w:
            w.write(x[4000:])
        with WavReader(self.p("d.wav")) as r:
            self.assertLess(np.abs(r.read(0, 9000)[:, 0] - x).max(), 2e-7)


class SenalTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v, cls.partes = sa.voz(20, SR, semilla=1)

    def test_ida_y_vuelta_exacta(self):
        for sr in (16000, 22050, 44100, 48000):
            x = np.random.RandomState(2).randn(sr).astype(np.float32) * 0.1
            fr = clean.Frames(sr)
            self.assertGreater(sa.si_sdr(fr.inverse(fr.forward(x), len(x)), x), 120, sr)

    def test_el_ruido_baja_y_la_voz_se_queda(self):
        for tipo, minimo in (("blanco", 6.0), ("rosa", 4.0)):
            for snr in (28, 18):
                m, _ = sa.suma(self.v, sa.ruido(tipo, 20, SR, snr), snr)
                y, info = clean.reduce_noise(m, SR)
                with self.subTest(tipo=tipo, snr=snr):
                    self.assertGreater(sa.si_sdr(y, self.v) - sa.si_sdr(m, self.v), minimo if snr == 18 else minimo / 2)
                    self.assertLess(abs(info["snr_before"] - snr), 5.0)
                    pausa = np.concatenate([np.arange(int(b * SR) + 2400, int(a * SR) - 1200) for (_, b), (a, _) in zip(self.partes, self.partes[1:])])
                    baja = 10 * np.log10(np.mean(m[pausa] ** 2) / np.mean(y[pausa] ** 2))
                    self.assertGreater(baja, 0.7 * info["cut_db"])

    def test_una_toma_limpia_no_se_toca(self):
        y, info = clean.reduce_noise(self.v, SR)
        self.assertEqual(info["cut_db"], 0.0)
        self.assertTrue(np.array_equal(y, self.v))
        z, _ = clean.reduce_noise(np.where(np.abs(self.v) < 1e-3, 0, self.v).astype(np.float32), SR)  # pausas en silencio digital
        self.assertTrue(np.isfinite(z).all())

    def test_respeta_no_y_si(self):
        m, _ = sa.suma(self.v, sa.ruido("blanco", 20, SR), 20)
        self.assertTrue(np.array_equal(clean.reduce_noise(m, SR, "no")[0], m))
        self.assertGreaterEqual(clean.reduce_noise(self.v, SR, "yes")[1]["cut_db"], 8.0)

    def test_quita_el_zumbido(self):
        for snr in (25, 10, 0):
            m, _ = sa.suma(self.v, sa.ruido("zumbido", 20, SR), snr)
            s = clean.HumScan(SR, 20)
            s.add(m)
            hum = s.result()
            self.assertIsNotNone(hum, snr)
            self.assertAlmostEqual(hum["hz"], 50.03, delta=0.25)  # el valor fino lo busca remove_hum()
            y = clean.remove_hum(m, SR, hum)
            self.assertGreater(sa.si_sdr(y, self.v), 35, snr)

    def test_ni_la_voz_ni_la_musica_son_zumbido(self):
        for x in (self.v, sa.voz(20, SR, tono=100, semilla=5, varia=0.0)[0], sa.voz(20, SR, tono=120, semilla=6, varia=0.0)[0], sa.musica(20, SR, 1), sa.musica(20, SR, 2)):
            s = clean.HumScan(SR, 20)
            s.add(x)
            self.assertIsNone(s.result())

    def test_el_eco_se_nota_y_se_reduce(self):
        v = self.v[: 10 * SR]
        con = sa.sala(v, SR, 0.7, 2.0)
        self.assertLess(clean.echo_level(v, SR), clean.ECHO_DB)
        self.assertGreater(clean.echo_level(con, SR), clean.ECHO_DB)
        y, _ = clean.reduce_echo(con, SR)
        self.assertGreater(sa.si_sdr(y, v), sa.si_sdr(con, v) + 1.0)
        self.assertGreater(sa.si_sdr(clean.reduce_echo(v, SR)[0], v), 15.0)  # y a una voz seca casi no le hace nada

    def test_reconoce_lo_saturado(self):
        fuerte = np.clip(self.v / np.abs(self.v).max() * 4, -1, 1)
        self.assertGreater(clean.saturated(*clean.flat_tops(fuerte[None], SR)).mean(), 0.15)
        self.assertGreater(clean.saturated(*clean.flat_tops(np.stack([0 * fuerte, 0.5 * fuerte]), SR)).mean(), 0.15)
        nota = np.sin(2 * np.pi * 300 * np.arange(10 * SR) / SR).astype(np.float32)  # la punta de un tono puro es ancha, pero no plana
        for x in (self.v / np.abs(self.v).max(), nota):
            self.assertEqual(clean.saturated(*clean.flat_tops(x[None], SR)).sum(), 0)

    def test_musica_y_ruido_no_son_lo_mismo(self):
        self.assertGreater(clean.tonal_share(sa.musica(6, SR), SR), 0.4)
        self.assertLess(clean.tonal_share(sa.ruido("rosa", 6, SR), SR), 0.1)


class RitmoTest(unittest.TestCase):
    """El trap y el reggaeton son casi todo bateria: no tienen notas, y se tomaban por ruido. Se entrenaba con el ritmo dentro."""

    def bateria(self, segundos=5.8, bpm=95):
        r, n = np.random.RandomState(3), int(segundos * SR)
        y, paso = np.zeros(n), 60.0 / bpm / 4
        for k in range(int(segundos / paso)):
            a = int(k * paso * SR)
            t = np.arange(min(n - a, int(0.12 * SR))) / SR
            if k % 8 in (0, 3, 6):
                y[a : a + len(t)] += np.sin(2 * np.pi * 55 * t) * np.exp(-t * 30)
            if k % 8 == 4:
                y[a : a + len(t)] += r.normal(size=len(t)) * np.exp(-t * 40) * 0.6
            y[a : a + len(t)] += r.normal(size=len(t)) * np.exp(-t * 150) * 0.15
        return y

    def test_la_bateria_lleva_pulso_y_el_ruido_no(self):
        r, n = np.random.RandomState(1), int(5.8 * SR)
        for bpm in (72, 95, 140):
            self.assertGreater(clean.beat(self.bateria(bpm=bpm), SR), 0.6)
        golpes = np.zeros(n)
        golpes[r.randint(0, n, 40)] = 1.0
        for ruido in (r.normal(size=n), np.convolve(golpes, r.normal(size=600) * np.exp(-np.linspace(0, 6, 600)), mode="same"), np.cumsum(r.normal(size=n)) * 0.01):
            self.assertLess(clean.beat(ruido, SR), clean.MUSIC_BEAT)
        self.assertEqual(clean.beat(np.zeros(n), SR), 0.0)
        self.assertEqual(clean.beat(np.zeros(100), SR), 0.0)

    def test_se_separa_aunque_no_haya_notas(self):
        self.assertTrue(clean.is_music({"accomp_db": 3.0, "tonal": 0.1, "beat": 0.75}))
        self.assertFalse(clean.is_music({"accomp_db": 3.0, "tonal": 0.1, "beat": 0.3}))   # ruido fuerte
        self.assertFalse(clean.is_music({"accomp_db": -40.0, "tonal": 0.1, "beat": 0.9}))  # lo que se escapa de una voz sola
        self.assertTrue(clean.is_music({"accomp_db": -20.0, "tonal": 0.4}))                # de un estado guardado antes


class DebajoTest(Temporal):
    """¿Suena musica debajo? Sin separar nada: para comprobar lo que se marca como voz sola, y para cuando no hay con que separar."""

    @classmethod
    def setUpClass(cls):
        cls.ana, cls.leo = sa.voz(60, SR, tono=195, garganta=1.15, semilla=1)[0], sa.voz(60, SR, tono=105, semilla=3)[0]

    def fuente(self, x, sr=SR):
        src = clean.Source(guarda(self.p("d.wav"), x, sr))
        self.addCleanup(src.close)
        return src

    def test_una_voz_sola_no_es_musica(self):
        """Con reverb, coros, dobles o ruido tampoco: sus colas y sus notas caen con ella, y no lleva esos graves."""
        v = self.ana[: 30 * SR]
        coro = 0.6 * v + sum(0.3 * sa.voz(30, SR, tono=195 * 2 ** (st / 12), garganta=1.15, semilla=1)[0][: len(v)] for st in (4, 7))
        for nombre, x in (("limpia", v), ("grave", self.leo[: 30 * SR]), ("sala", sa.sala(v, SR, 1.2, 2.0)), ("coros", coro), ("coros con sala", sa.sala(coro, SR, 1.2, 2.0)), ("dos a la vez", v + self.leo[: 30 * SR]),
                          ("susurro", sa.susurro(30, SR)), ("ruido", sa.suma(v, sa.ruido("rosa", 30, SR), 20)[0]), ("mucho ruido", sa.suma(v, sa.ruido("blanco", 30, SR), 15)[0])):
            with self.subTest(nombre):
                self.assertLess(clean.under(x, SR), 0.0)
        for x in (np.zeros(30 * SR, np.float32), v[: 3 * SR]):  # de tan poco no se dice nada
            self.assertLess(clean.under(x, SR), 0.0)

    def test_con_musica_debajo_se_nota(self):
        for semilla in range(3):
            for snr in (0, 6, 12):
                with self.subTest(semilla=semilla, snr=snr):
                    self.assertGreater(clean.under(sa.suma(self.ana[: 30 * SR], sa.musica(30, SR, semilla), snr)[0], SR), clean.UNDER_SURE)

    def test_da_igual_la_frecuencia_del_archivo(self):
        x = sa.suma(self.ana[: 30 * SR], sa.musica(30, SR), 10)[0]
        for sr in (16000, 44100, 48000):
            y = np.interp(np.arange(30 * sr) / sr, np.arange(len(x)) / SR, x).astype(np.float32)
            self.assertAlmostEqual(clean.under(y, sr), clean.under(x, SR), delta=0.4)

    def test_que_medios_minutos_cuentan(self):
        self.assertEqual(clean.loud_spots([-3.0, 0.4, -2.0, -4.0]), [])  # uno que solo lo parece, solo
        self.assertEqual(clean.loud_spots([-3.0, 0.4, 2.0, -4.0]), [1, 2])  # y al lado de uno claro
        self.assertEqual(clean.loud_spots([0.4, 0.8, 0.9, 0.7]), [0, 1, 2, 3])  # o en todo el audio
        self.assertEqual(clean.loud_spots([-3.0, 0.4, -2.0], strict=False), [1])  # si luego lo confirma el separador
        self.assertEqual(clean.spread_spots([3], 300.0), [[60.0, 150.0]])
        self.assertEqual(clean.spread_spots([0, 1, 8], 260.0), [[0.0, 90.0], [210.0, 260.0]])

    def test_lo_marcado_como_voz_sola(self):
        sep = sa.Separador()
        rep = clean.analyze(self.fuente(self.ana), sep, "no", alone=True)
        self.assertEqual((rep["music"], sep.tramos, len(rep["under"]), "music_left" in rep), (None, 0, 2, False))  # ni se toca el separador
        # Con musica: lo confirma el separador, y si no lo hay se dice donde.
        x = sa.con_musica(self.ana, sa.suma(self.ana, sa.musica(60, SR), 10)[1])
        rep = clean.analyze(self.fuente(x), sep, "no", alone=True)
        self.assertAlmostEqual(rep["music"]["db"], -12.5, delta=2.0)
        rep = clean.analyze(self.fuente(x), None, "no", alone=True)
        self.assertEqual((rep["music"], rep["music_left"], rep["music_at"]), (None, True, [[0.0, 60.0]]))

    def test_si_el_separador_dice_que_no_es_musica_manda_el(self):
        """Una falsa alarma cuesta unos segundos; quitarle a una voz lo que no lleva, calidad."""
        v = self.ana

        class Nada:
            def separate(self, x, sr):
                return {"vocals": x, "other": 0.003 * x}

        with mock.patch.object(clean, "under", return_value=5.0):
            rep = clean.analyze(self.fuente(v), Nada(), "no", alone=True)
        self.assertEqual((rep["music"], len(rep["probes"])), (None, 2))

    def test_el_zumbido_no_es_musica(self):
        x = sa.suma(self.ana, sa.ruido("zumbido", 60, SR), 15)[0]
        self.assertGreater(clean.under(x[: 30 * SR], SR), 0)
        rep = clean.analyze(self.fuente(x), None, "no", alone=True)
        self.assertEqual((rep["hum"] is not None, rep["music_left"], rep["music_at"]), (True, False, []))

    def test_sin_la_casilla_y_sin_separador_tambien(self):
        """«Seguir sin quitar la musica»: antes un trap entero pasaba por voz, porque solo se miraba si habia notas en lo mas callado."""
        x = sa.suma(self.ana, RitmoTest().bateria(60).astype(np.float32), 6)[0]
        self.assertFalse(clean.music_in_pauses(x[: 20 * SR], SR))
        self.assertTrue(clean.analyze(self.fuente(x), None)["music_left"])
        self.assertFalse(clean.analyze(self.fuente(self.ana), None)["music_left"])


class FuenteTest(Temporal):
    def test_por_tramos_da_lo_mismo_que_entero(self):
        for sr in (22050, 44100, 48000, 88200, 96000):
            x = sa.voz(4, 24000, semilla=3)[0]
            path = guarda(self.p("f.wav"), np.interp(np.arange(3 * sr) / sr, np.arange(len(x)) / 24000, x).astype(np.float32), sr)
            src = clean.Source(path)
            self.assertLessEqual(src.sr, 48000)
            entero = src.read(0, src.frames)[0]
            i = src.grid(1.3)
            tramo = src.read(i, src.sr)[0]
            m = src.sr // 50  # el borde del remuestreo no cuenta: para eso se lee contexto de mas
            self.assertLess(np.abs(tramo[m:-m] - entero[i + m : i + src.sr - m]).max(), 1e-5, sr)
            src.close()

    def test_los_bloques_cubren_todo_y_cortan_en_silencio(self):
        v, partes = sa.voz(200, 16000, semilla=4)
        env = clean.envelope(v, 16000)
        bl = clean.plan_blocks(env, 200.0)
        self.assertEqual((bl[0][0], bl[-1][1]), (0.0, 200.0))
        self.assertGreater(len(bl), 2)
        for (_, b), (a, _) in zip(bl, bl[1:]):
            self.assertEqual(a, b)
            self.assertFalse(any(x + 0.1 < a < y - 0.1 for x, y in partes), "corta una frase en %.2f" % a)
        self.assertTrue(all(b - a < clean.BLOCK + clean.SLACK + 5.1 for a, b in bl))

    def _analiza(self, x, music="auto", sr=SR, **kw):
        src = clean.Source(guarda(self.p("x.wav"), x, sr))
        sep = sa.Separador()
        try:
            rep = clean.analyze(src, sep, music)
        finally:
            src.close()
        return rep, clean.make_plan(rep, music=music, **kw), sep

    def test_limpio(self):
        v = sa.voz(30, SR, semilla=6)[0]
        rep, (plan, notas), _ = self._analiza(v)
        self.assertIsNone(rep["music"])
        self.assertEqual((plan["separate"], plan["echo"], plan["hum"]), ("no", False, None))
        self.assertEqual(notas, ["Suena limpio: no hace falta tocarlo."])
        self.assertGreater(rep["snr_db"], 38)

    def test_con_musica(self):
        v = sa.voz(30, SR, semilla=7)[0]
        m, puesto = sa.suma(v, sa.musica(30, SR), 12)
        rep, (plan, notas), sep = self._analiza(sa.con_musica(v, puesto))
        self.assertEqual(plan["separate"], "where")
        self.assertAlmostEqual(rep["music"]["db"], -12 - 2.5, delta=2.0)
        self.assertIn("música", notas[0])
        self.assertGreaterEqual(sep.tramos, 2)
        _, (plan, notas), _ = self._analiza(sa.con_musica(v, puesto), music="no")
        self.assertEqual(plan["separate"], "no")

    def test_sin_separador_tambien_se_nota_la_musica(self):
        v = sa.voz(30, SR, semilla=7)[0]
        for x, hay in ((v, False), (sa.suma(v, sa.musica(30, SR), 20)[0], True), (sa.suma(v, sa.ruido("rosa", 30, SR), 20)[0], False), (sa.suma(v, sa.ruido("zumbido", 30, SR), 20)[0], False)):
            src = clean.Source(guarda(self.p("s.wav"), x))
            rep = clean.analyze(src, None)
            src.close()
            self.assertEqual(rep["music_left"], hay)
            plan, notas = clean.make_plan(rep, separator=False)
            self.assertEqual((plan["separate"], bool(plan.get("music_left")), "falta el modelo de separación" in " ".join(notas)), ("no", hay, hay))

    def test_solo_musica_y_silencio(self):
        z = np.zeros(SR * 12, np.float32)
        self.assertIn("silencio", self._analiza(z + 1e-5)[0]["problem"])
        rep, _, _ = self._analiza(sa.con_musica(0.001 * sa.voz(12, SR)[0], sa.musica(12, SR)))
        self.assertIn("No se oye ninguna voz", rep["problem"])

    def test_canales_raros(self):
        v = sa.voz(12, SR, semilla=8)[0]
        for x, canal in ((np.stack([v, v * 0]), "left"), (np.stack([v * 0, v]), "right"), (np.stack([v, -v]), "left"), (np.stack([v, v]), "mean")):
            rep, _, _ = self._analiza(x, music="no")
            self.assertEqual(rep["use_channels"], canal)

    def test_botones(self):
        v = sa.voz(15, SR, semilla=9)[0]
        rep, _, _ = self._analiza(v)
        self.assertEqual(clean.make_plan(rep, music="yes")[0]["separate"], "all")
        self.assertTrue(clean.make_plan(rep, echo="yes")[0]["echo"])
        self.assertEqual(clean.make_plan(rep, noise="no")[0]["noise"], "no")
        for v_, r in ((None, "auto"), ("sí", "yes"), ("si", "yes"), (True, "yes"), ("no", "no"), (False, "no"), ("AUTO", "auto")):
            self.assertEqual(clean.parse_choice(v_), r)
        with self.assertRaises(ValueError):
            clean.parse_choice("quizas")

    def test_limpiar_un_bloque_con_musica(self):
        v = sa.voz(30, SR, semilla=10)[0]
        _, puesto = sa.suma(v, sa.musica(30, SR, 3), 6)
        x = sa.con_musica(v, puesto)
        plan = {"separate": "all", "noise": "auto", "echo": False, "hum": None}
        y, info, acomp = clean.clean_block(x, SR, plan, SR * 3, SR * 20, sa.Separador(), True)
        self.assertEqual((len(y), len(acomp), info["separated"]), (SR * 20, 400, True))
        ref = v[SR * 3 : SR * 23]
        self.assertGreater(sa.si_sdr(y, ref), sa.si_sdr(x.mean(axis=0)[SR * 3 : SR * 23], ref) + 15)

    def test_con_el_separador_bueno_se_queda_solo_la_voz_del_centro(self):
        """El bueno trabaja en estereo hasta el final y hace el solo lo del eco: ni se le devuelve el resto ni se pasa la prediccion lineal."""
        r = np.random.RandomState(0)
        voz = sa.voz(12, SR, tono=195, semilla=1)[0]
        lados = r.normal(size=len(voz)).astype(np.float32) * 0.02
        pasos = []

        class Bueno:
            def separate(self, x, sr):
                pasos.append("voz")
                v = np.stack([voz + lados, voz - lados])[:, : x.shape[1]]
                return {"vocals": v, "other": x - v}

            def dry(self, v, sr):
                pasos.append(("seca", v.shape))
                return np.repeat(v.mean(axis=0, keepdims=True), 2, axis=0)

        x = np.stack([voz + lados, voz - lados]) + 0.05 * r.normal(size=(2, len(voz))).astype(np.float32)
        plan = {"separate": "where", "noise": "no", "echo": True, "hum": None}
        with mock.patch.object(clean, "reduce_echo", side_effect=AssertionError("sobra")), mock.patch.object(clean, "merge_voice", side_effect=AssertionError("sobra")):
            y, info, musica = clean.clean_block(x.astype(np.float32), SR, plan, separator=Bueno())
            self.assertEqual(pasos, ["voz", ("seca", x.shape)])
            self.assertTrue(info["separated"] and info["dry"])
            self.assertGreater(sa.si_sdr(y, voz), 25.0)  # solo le ha repasado los agudos que tapaba el ruido (mend.py)
            self.assertGreater(musica.mean(), 0)
            self.assertTrue(np.nanmean(info["hurt"]) > 2.0 and np.isnan(info["hurt"]).any())  # y dice donde ha salido peor
            # Sin musica pero con eco de habitacion tambien sirve: solo la segunda red.
            pasos.clear()
            _, info, musica = clean.clean_block(x.astype(np.float32), SR, plan, separator=Bueno(), separate=False)
            self.assertEqual((pasos, info["separated"], info["dry"], musica), ([("seca", x.shape)], False, True, None))
            # Lo que se devuelve es solo lo pedido, sin el contexto de los lados, y lo que se dice de cada momento tambien.
            y, info, _ = clean.clean_block(x.astype(np.float32), SR, plan, 3 * SR, 6 * SR, Bueno())
            self.assertEqual((len(y), len(info["hurt"]) >= 120), (6 * SR, True))
            self.assertLess(np.abs(y - clean.clean_block(x.astype(np.float32), SR, plan, separator=Bueno())[0][3 * SR : 9 * SR]).max(), 1e-3)

    def test_a_la_voz_ya_separada_no_se_le_pasa_el_reductor_de_ruido(self):
        """Tomaba por ruido la cola de cada silaba y se la comia: un 15 % mas de error, y agujeros. Si solo se ha quitado la reverb puede quedar
        ruido de verdad; y si se pide, se pasa siempre."""
        r = np.random.RandomState(0)
        voz = sa.voz(12, SR, semilla=1)[0]

        class Bueno:
            def separate(self, x, sr):
                return {"vocals": x, "other": 0 * x}

            def dry(self, v, sr):
                return v

        def corte(ruido, separa, noise="auto"):
            x = np.repeat((voz + ruido * r.normal(size=len(voz)).astype(np.float32))[None], 2, axis=0)
            return clean.clean_block(x, SR, {"noise": noise, "echo": True}, separator=Bueno(), separate=separa)[1]["cut_db"]

        self.assertEqual([corte(0.01, True), corte(1e-5, False), corte(0.01, False, "no")], [0.0, 0.0, 0.0])
        self.assertGreater(corte(0.01, False), 5.0)
        self.assertGreater(corte(0.01, True, "yes"), 5.0)

    def test_no_carga_el_archivo_entero(self):
        """Un audio de 20 minutos: nunca se piden mas de 70 s de una vez."""
        v = sa.voz(40, 8000, semilla=11)[0]
        path = guarda(self.p("largo.wav"), np.tile(v, 30), 8000)
        pedido, leer = [], WavReader.read

        def espia(self, start, count):
            pedido.append(count / self.sr)
            return leer(self, start, count)

        WavReader.read = espia
        try:
            src = clean.Source(path)
            rep = clean.analyze(src, sa.Separador())
            for a, b in clean.plan_blocks(rep["env"], src.seconds)[:3]:
                clean.read_block(src, a, b)
            src.close()
        finally:
            WavReader.read = leer
        self.assertEqual(rep["seconds"], 1200.0)
        self.assertLess(max(pedido), 71.0)

    def test_se_puede_parar_a_mitad(self):
        src = clean.Source(guarda(self.p("p.wav"), sa.voz(40, SR)[0]))
        with self.assertRaises(clean.Cancelled):
            clean.analyze(src, sa.Separador(), cancelled=lambda: True)
        src.close()


@unittest.skipUnless(STEMS and os.path.isfile(STEMS), "SURGE_STEMS_MODEL no apunta al modelo oficial")
class HTDemucsTest(unittest.TestCase):
    def test_reconoce_la_musica_con_el_modelo_de_verdad(self):
        from surge_voice import stems

        class Real:
            m = stems.load_model(STEMS, stems.MODELS["htdemucs"]["sha256"])

            def separate(self, x, sr):
                return stems.separate(self.m, x, sr)

        m = sa.musica(5.8, 44100)
        p, _ = clean.music_probe(np.stack([m, m]), 44100, Real())
        self.assertGreater(p["accomp_db"], clean.MUSIC_DB)
        self.assertGreater(p["tonal"], clean.MUSIC_TONAL)


if __name__ == "__main__":
    unittest.main()
