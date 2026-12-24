"""Pruebas de la eleccion de frases y de la separacion por personas (python -m unittest desde ai/worker). Solo voces sinteticas."""
import os
import sys
import unittest

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")  # con mas hilos, las matrices pequenas van mucho mas lentas

import numpy as np  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

import senales_auto as sa  # noqa: E402
from surge_voice import clean, pick, voicefeat  # noqa: E402

SR = 24000


def reparto(ps):
    """{etiqueta: parte de los segundos}"""
    t = sum(p["seconds"] for p in ps) or 1.0
    return {k: sum(p["seconds"] for p in ps if p["label"] == k) / t for k in (pick.GOOD, pick.REGULAR, pick.OUT)}


def frase(**kw):
    p = {"seconds": 4.0, "voiced": 3.0, "active": 3.6, "level_db": -23.0, "f0": 150.0, "strength": 0.9, "overlap": 0.0, "dark_db": 8.0, "snr_db": 45.0,
         "echo_db": -25.0, "src": 1, "block": 0, "start": 0.0, "hist": {"6": 300}}
    p.update(kw)
    p["score"], p["label"], p["why"] = pick.judge(p)
    return p


class RasgosTest(unittest.TestCase):
    def test_tono(self):
        t = np.arange(16000 * 2) / 16000
        for f in (80, 180, 440, 900):
            x = sum(np.sin(2 * np.pi * f * k * t) / k for k in range(1, 8) if f * k < 7500) * 0.1
            f0, _, _ = voicefeat.pitch_track(x.astype(np.float32))
            self.assertGreater((f0[10:-10] > 0).mean(), 0.98)
            self.assertLess(abs(1200 * np.log2(np.median(f0[10:-10]) / f)), 10)
        f0, _, _ = voicefeat.pitch_track((0.1 * np.random.RandomState(0).randn(32000)).astype(np.float32))
        self.assertLess((f0 > 0).mean(), 0.1)

    def test_dos_voces_a_la_vez(self):
        a, b = sa.voz(12, SR, tono=110, semilla=1)[0], sa.voz(12, SR, tono=205, garganta=1.15, semilla=2)[0]
        sola = pick.phrases_of_block(a, SR, 0.0)
        juntas = pick.phrases_of_block(a + b, SR, 0.0)
        self.assertLess(np.median([p["overlap"] for p in sola if p["active"] > 1]), 0.5)
        self.assertGreater(np.median([p["overlap"] for p in juntas if p["active"] > 1]), 0.8)


class FrasesTest(unittest.TestCase):
    def test_encuentra_cada_frase(self):
        v, partes = sa.voz(40, SR, semilla=3)
        ps = pick.phrases_of_block(v, SR, 100.0)
        self.assertEqual(len(ps), len(partes))
        for p, (a, b) in zip(ps, partes):
            self.assertAlmostEqual(p["start"] - 100, a, delta=0.4)
            self.assertAlmostEqual(p["end"] - 100, b, delta=0.4)
            self.assertLessEqual(p["start"] - 100, a + 0.02)  # nunca se come el principio

    def test_una_frase_larguisima_se_parte(self):
        v, partes = sa.voz(40, SR, semilla=4, frase=(36, 37))
        ps = pick.phrases_of_block(v, SR, 0.0)
        self.assertGreater(len(ps), 2)
        self.assertLessEqual(max(p["seconds"] for p in ps), pick.MAX_PHRASE + 0.5)
        self.assertAlmostEqual(sum(p["seconds"] for p in ps), partes[-1][1] - partes[0][0], delta=1.0)

    def test_etiquetas(self):
        v, _ = sa.voz(24, SR, semilla=5)
        r = reparto(pick.phrases_of_block(v, SR, 0.0, 45.0))
        self.assertGreater(r[pick.GOOD], 0.9)
        r = reparto(pick.phrases_of_block(v, SR, 0.0, 8.0))  # tenia mucho ruido
        self.assertEqual(r[pick.GOOD], 0.0)
        clip = np.zeros(480, bool)
        clip[::4] = True
        r = reparto(pick.phrases_of_block(v, SR, 0.0, 45.0, None, clip))
        self.assertGreater(r[pick.OUT], 0.9)
        ps = pick.phrases_of_block(sa.susurro(20, SR, 6), SR, 0.0, 45.0)
        self.assertEqual(reparto(ps)[pick.GOOD], 0.0)
        self.assertIn("Es un susurro.", {p["why"] for p in ps})
        self.assertEqual(pick.phrases_of_block(np.zeros(SR * 5, np.float32), SR, 0.0), [])

    def test_la_musica_que_habia_debajo_baja_la_nota(self):
        v, _ = sa.voz(20, SR, semilla=7)
        nota = lambda db: np.mean([p["score"] for p in pick.phrases_of_block(v, SR, 0.0, 45.0, np.full(400, 10 ** ((-23 + db) / 10)))])
        n = [nota(db) for db in (-40, -15, -5, 5)]
        self.assertEqual(n, sorted(n, reverse=True))
        self.assertGreater(n[0] - n[-1], 20)

    def test_una_cancion_no_es_una_entrevista(self):
        """La voz de una cancion corriente (musica tan fuerte como ella, reverb y dobles) sirve; esas mismas medidas en una
        entrevista, no. Asi se tiraban dos tercios de la voz de ocho canciones."""
        for m in (0.0, 3.0, 6.0):
            self.assertNotEqual(frase(song=True, music_db=m, echo_db=-14.0)["label"], pick.OUT)
            self.assertNotEqual(frase(song=True, music_db=m, overlap=0.95)["label"], pick.OUT)
            self.assertLess(frase(music_db=m, noisy=True)["score"], frase(song=True, music_db=m)["score"] - 15)  # eso era ruido
        self.assertEqual(frase(overlap=0.95)["label"], pick.OUT)
        self.assertEqual(frase(music_db=-18.0, overlap=0.95)["label"], pick.OUT)  # dos hablando con musiquita de fondo
        self.assertEqual(frase(song=True, music_db=2.0)["label"], pick.GOOD)
        self.assertEqual(frase(song=True, music_db=14.0)["label"], pick.OUT)  # ahi ya no hay voz
        # Se sabe por lo fuerte que suena la musica en el trozo.
        v, _ = sa.voz(20, SR, semilla=7)
        for db, es in ((3.0, True), (-20.0, False)):
            ps = pick.phrases_of_block(v, SR, 0.0, 45.0, np.full(400, 10 ** ((-23 + db) / 10)))
            self.assertEqual({p["song"] for p in ps}, {es})
        self.assertFalse(any(p["song"] for p in pick.phrases_of_block(v, SR, 0.0, 45.0, np.full(400, 10 ** (-2.0)), noisy=True)))
        # Y se sigue prefiriendo lo mas limpio.
        n = [frase(song=True, music_db=m, echo_db=e, overlap=o)["score"] for m, e, o in ((-10.0, None, 0.1), (3.0, None, 0.1), (3.0, -14.0, 0.1), (3.0, -14.0, 0.95))]
        self.assertEqual(n, sorted(n, reverse=True))

    def test_manda_lo_que_se_ha_estropeado_y_no_lo_fuerte_que_sonaba_la_musica(self):
        """Con el separador bueno se sabe, banda a banda, donde la musica tapaba la voz. En ocho canciones de voz conocida el volumen de la musica no
        decia nada (todas las frases sacaban 80 puntos) y esto acierta."""
        n = [frase(song=True, music_db=2.0, hurt=h)["score"] for h in (2.0, 3.0, 4.5, 6.0, 9.0)]
        self.assertEqual(n, sorted(n, reverse=True))
        self.assertGreater(n[0] - n[3], 25)
        self.assertEqual(frase(song=True, music_db=5.0, hurt=2.5)["why"], "Se oye clara.")
        # No tira ninguna que sin eso valiera: a quien da pocas canciones le hacen falta. Pero entre las regulares van antes las que han salido mejor.
        self.assertEqual({frase(song=True, music_db=5.0, hurt=h, clip=c)["label"] for h in (6.5, 9.0, 40.0) for c in (0.0, 0.2)}, {pick.REGULAR})
        self.assertEqual(frase(song=True, music_db=5.0, hurt=9.0, clip=0.2, snr_db=8.0)["label"], pick.OUT)  # a esta ya la tiraban el ruido y lo saturado
        ps = [frase(song=True, music_db=5.0, hurt=h, start=10.0 * i) for i, h in enumerate((20.0, 9.0, 30.0, 8.5))]
        self.assertEqual({p["hurt"] for p in pick.choose(ps, 600.0, 8.0)}, {8.5, 9.0})
        self.assertEqual([frase(song=True, music_db=2.0, hurt=h)["why"] for h in (4.0, 7.0)], ["Tenía música debajo.", "La música tapa la voz."])
        self.assertEqual([frase(music_db=2.0, noisy=True, hurt=7.0)["why"], frase(echo_db=None, hurt=7.0)["why"]], ["El ruido tapa la voz.", "Suena con mucho eco."])

    def test_a_cada_frase_lo_suyo(self):
        """La medida va cada 50 ms desde el principio del bloque; donde no hay voz no hay numero."""
        ps = [frase(start=101.0, end=103.0, song=True, music_db=2.0), frase(start=104.0, end=106.0, song=True, music_db=2.0), frase(start=108.0, end=109.5)]
        antes = [dict(p) for p in ps]
        h = np.full(200, np.nan)
        h[20:60], h[80:120] = 3.0, 8.0
        h[30:35] = np.nan
        pick.mark_hurt(ps, h, 100.0)
        self.assertEqual([p.get("hurt") for p in ps], [3.0, 8.0, None])
        self.assertGreater(ps[0]["score"], ps[1]["score"] + 30)
        self.assertEqual(ps[2], antes[2])
        pick.mark_hurt(antes, None, 100.0)  # el separador ligero no lo sabe: la nota de siempre
        self.assertEqual(antes[0]["score"], frase(song=True, music_db=2.0)["score"])

    def test_motivos_con_palabras(self):
        self.assertEqual(frase()["label"], pick.GOOD)
        self.assertEqual(frase(seconds=0.6, active=0.4, voiced=0.3)["why"], "Es demasiado corta.")
        self.assertEqual(frase(overlap=0.95)["label"], pick.OUT)
        self.assertEqual(frase(overlap=0.8)["label"], pick.REGULAR)
        self.assertEqual(frase(music_db=20)["why"], "Es música, no voz.")
        self.assertEqual(frase(echo_db=-8)["why"], "Suena con eco.")

    def test_lo_recortado_en_una_cancion_resta_menos(self):
        """Un master pasado de volumen recorta el bombo, no la voz: con las cuentas de una grabacion se tiraba media cancion."""
        self.assertEqual(frase(clip=0.2)["label"], pick.OUT)
        self.assertNotEqual(frase(clip=0.2, song=True, music_db=-6)["label"], pick.OUT)
        self.assertLess(frase(clip=0.2, song=True, music_db=-6)["score"], frase(song=True, music_db=-6)["score"])

    def test_un_grito_se_reconoce_por_comparacion(self):
        ps = [frase(start=i * 5.0) for i in range(10)]
        ps.append(frase(f0=320.0, level_db=-10.0, strength=0.7))
        ps.append(frase(f0=320.0, level_db=-10.0, strength=0.95))  # cantar fuerte y agudo no es gritar
        pick.mark_shouts(ps)
        self.assertEqual(ps[-2]["why"], "Es un grito.")
        self.assertEqual(ps[-1]["label"], pick.GOOD)
        self.assertTrue(all(p["label"] == pick.GOOD for p in ps[:10]))


class PersonasTest(unittest.TestCase):
    @staticmethod
    def video(src, *voces):
        ps = []
        for b, (tono, garganta, semilla) in enumerate(voces):
            for p in pick.phrases_of_block(sa.voz(40, SR, tono=tono, garganta=garganta, semilla=semilla)[0], SR, b * 60.0):
                p.update(src=src, block=b, quien=tono)
                ps.append(p)
        return ps

    def test_una_persona_es_un_grupo(self):
        ps = self.video(1, (120, 1.0, 1), (120, 1.0, 2))
        pick.group_speakers(ps)
        self.assertEqual(len(pick.main_groups(pick.speaker_groups(ps))), 1)

    def test_dos_personas_son_dos_grupos(self):
        ps = self.video(1, (115, 1.0, 3), (210, 1.18, 4))
        pick.group_speakers(ps)
        g = pick.main_groups(pick.speaker_groups(ps))
        self.assertEqual([x["id"] for x in g], ["A", "B"])
        self.assertAlmostEqual(sum(x["share"] for x in g), 1.0, delta=0.05)
        for k in (0, 1):
            self.assertEqual(len({p["quien"] for p in ps if p.get("speaker") == k}), 1)
            m = pick.sample_phrases(ps, k)
            self.assertEqual(len(m), 3)
            self.assertTrue(all(p["speaker"] == k for p in m))

    def test_la_misma_persona_en_dos_videos(self):
        ps = self.video(1, (120, 1.0, 5)) + self.video(2, (120, 1.0, 6))
        pick.group_speakers(ps)
        self.assertEqual(len(pick.main_groups(pick.speaker_groups(ps))), 1)

    def test_si_no_esta_claro_lo_dice_y_no_las_junta(self):
        q = pick.Q
        c = np.eye(q)[np.triu_indices(q)].tolist()

        def grupos(distancia):
            """Dos voces con el mismo tono y la misma variacion, separadas justo esa distancia (15 s de voz cada una)."""
            lejos = np.sqrt(distancia * (213.0 * 2 / 1500 + 0.6))
            ps = [frase(start=i * 5.0, stats={"n": 300, "m": [lejos * (i % 2)] + [0.0] * (q - 1), "c": c, "f": 84.0}) for i in range(10)]
            duda = pick.group_speakers(ps)
            return duda, len(pick.main_groups(pick.speaker_groups(ps)))

        self.assertEqual(grupos(pick.DOUBT_LIMIT - 0.2), (False, 1))
        self.assertEqual(grupos((pick.DOUBT_LIMIT + pick.SAME_MIC_LIMIT) / 2), (True, 2))
        self.assertEqual(grupos(pick.SAME_MIC_LIMIT + 0.2), (False, 2))

    def test_nombres_de_grupo(self):
        self.assertEqual([pick.group_name(k) for k in (0, 1, 25, 26)], ["A", "B", "Z", "A1"])


class EleccionTest(unittest.TestCase):
    def test_no_se_pasa_ni_mete_malas(self):
        ps = [frase(start=i * 5.0, hist={str(4 + i % 5): 300}) for i in range(100)] + [frase(overlap=0.95) for _ in range(20)]
        s = pick.choose(ps, 120.0)
        self.assertAlmostEqual(sum(p["seconds"] for p in s), 120, delta=6)
        self.assertTrue(all(p["label"] == pick.GOOD for p in s))
        self.assertEqual(len(pick.choose(ps, 1e9)), 100)

    def test_las_regulares_solo_si_faltan(self):
        ps = [frase(start=i * 5.0) for i in range(10)] + [frase(overlap=0.8, start=100 + i * 5.0) for i in range(40)]
        self.assertEqual(sum(p["label"] == pick.REGULAR for p in pick.choose(ps, 300.0, 40.0)), 0)
        s = pick.choose(ps, 300.0, 100.0)
        self.assertEqual((sum(p["label"] == pick.GOOD for p in s), sum(p["label"] == pick.REGULAR for p in s)), (10, 15))

    def test_variedad_de_tonos_y_de_audios(self):
        ps = [frase(start=i * 5.0, src=1, hist={"6": 300}) for i in range(90)]
        ps += [frase(start=i * 5.0, src=2, hist={"6": 300}) for i in range(10)]
        ps += [frase(start=500 + i * 5.0, src=1, hist={"12": 300}, score=80) for i in range(5)]  # los pocos agudos que hay
        s = pick.choose(ps, 100.0)
        self.assertEqual(sum("12" in p["hist"] for p in s), 5)
        self.assertGreaterEqual(sum(p["src"] == 2 for p in s), 7)

    def test_nivel(self):
        g = lambda db, pico=0.1, med=-30.0: 20 * np.log10(pick.level_gain({"level_db": db}, med, pico))
        self.assertAlmostEqual(g(-30), 10.0, places=3)
        self.assertAlmostEqual(g(-50), 16.0, places=3)  # una frase floja no se sube mas de 6 dB que las demas
        self.assertAlmostEqual(g(-30, pico=0.8), 20 * np.log10(10 ** (-1 / 20) / 0.8), places=3)  # ni se satura
        y = pick.fade(np.ones(SR, np.float32), SR)
        self.assertEqual((y[0], y[-1], y[SR // 2]), (0, 0, 1))


class LimpiezaYFrasesTest(unittest.TestCase):
    def test_una_voz_con_musica_acaba_en_frases_buenas(self):
        v, partes = sa.voz(30, SR, semilla=12)
        _, puesto = sa.suma(v, sa.musica(30, SR, 5), 10)
        y, info, acomp = clean.clean_block(sa.con_musica(v, puesto), SR, {"noise": "auto", "echo": False}, separator=sa.Separador())
        ps = pick.phrases_of_block(y, SR, 0.0, info["snr_before"], acomp)
        self.assertEqual(len(ps), len(partes))
        self.assertTrue(all(-17 < p["music_db"] < -8 for p in ps if p["active"] > 1))


class CancionTest(unittest.TestCase):
    def test_en_la_voz_de_una_cancion_los_dobles_restan_menos(self):
        """Se sabe por la musica que sonaba debajo o, si ya era la voz sola, porque lo dice quien llama."""
        a, b = sa.voz(20, SR, tono=195, garganta=1.15, semilla=1)[0], sa.voz(20, SR, tono=246, garganta=1.15, semilla=1)[0]
        x = 0.7 * a + 0.5 * b
        hablada, cantada = (pick.phrases_of_block(x, SR, 0.0, song=s) for s in (None, True))
        self.assertEqual([(p["start"], p["end"]) for p in hablada], [(p["start"], p["end"]) for p in cantada])
        self.assertTrue(any(p["label"] == pick.OUT and "dos voces" in p["why"] for p in hablada))
        self.assertFalse(any(p["label"] == pick.OUT for p in cantada))
        self.assertTrue(all(q["score"] >= p["score"] for p, q in zip(hablada, cantada)))


if __name__ == "__main__":
    unittest.main()
