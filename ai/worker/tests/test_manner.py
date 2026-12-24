"""Pruebas del perfil de canto (python -m unittest desde ai/worker): que cada medida sale como es en curvas de valores conocidos, y que
quien canta la usa sin salirse de lo que puede hacer una persona. Sin modelos ni grabaciones."""
import json
import os
import sys
import tempfile
import unittest

import numpy as np
from scipy import ndimage, signal

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from surge_voice import expression as ex
from surge_voice import manner

POP = {"glide": .3, "vibrato": .3, "tune": .35, "energy": .6, "breath": .35, "loose": .15}


def curves(seed=0, rate=5.6, depth=.6, delay=.25, share=1.0, slide=.09, scoop=0.0, scoop_t=.05, fall=0.0, fall_t=.08, off=.0, wander=.03, base=60, lines=12, count=9):
    """Curvas de tono inventadas con valores conocidos (no salen de expression.py): pasos logísticos, vibrato senoidal, subidas y caídas
    exponenciales. slide: s que tarda un paso entre el 10 y el 90 %. Devuelve [(f0, notas)] por frase."""
    r, out = np.random.default_rng(seed), []
    for _ in range(lines):
        at, notes, m = .3, [], base + r.integers(-3, 4)
        for k in range(count):
            size = r.uniform(.7, 1.4) if r.random() < .35 or k == count - 1 else r.uniform(.16, .4)
            notes.append([at, at + size, m + r.normal(0, off)])
            at += size
            m = int(np.clip(m + r.choice([-5, -4, -3, -2, -2, -1, 1, 2, 2, 3, 4, 5]), base - 9, base + 9))
        n = int((at + .35) / .01)
        t, p = (np.arange(n) + .5) * .01, np.full(n, notes[0][2])
        for a, b in zip(notes, notes[1:]):
            p += (b[2] - a[2]) / (1 + np.exp(-np.clip(4.394 / slide * (t - b[0]), -60, 60)))
        p -= scoop * np.exp(-np.maximum(t - notes[0][0], 0) / scoop_t) + fall * np.exp(-np.maximum(notes[-1][1] - t, 0) / fall_t)
        for a, b, _m in notes:
            if b - a >= .5 and r.random() < share and depth > 0:
                x = np.maximum(t - a - delay, 0)
                p += depth * np.clip(x / .12, 0, 1) * np.clip((b - t) / .05, 0, 1) * np.sin(2 * np.pi * (rate + r.normal(0, .25)) * x)
        w = signal.sosfiltfilt(signal.butter(2, [.4, 3], "band", fs=100, output="sos"), r.standard_normal(n + 400))[200:200 + n]
        p += wander * w / np.std(w)
        out.append((np.where((t >= notes[0][0]) & (t < notes[-1][1]), 440 * 2 ** ((p - 69) / 12), 0.0), notes))
    return out


def tomas(**k):
    """Curvas inventadas, con el nivel puesto a mano (sin audio) y cada nota como una sílaba."""
    out = []
    for i, (f0, notes) in enumerate(curves(**k)):
        syl = [(int(a * 100), int((a + b) * 50), int(b * 100)) for a, b, _m in notes]
        out.append({"x": None, "f0": f0, "level": np.where(f0 > 0, -20.0, -90.0), "syl": syl, "src": 0, "at": 20.0 * i})
    return out


class Medidas(unittest.TestCase):
    def test_vibrato(self):
        for hz, wide in ((4.8, .3), (5.6, .6), (6.8, 1.0)):
            v = manner.measure(tomas(rate=hz, depth=wide, delay=.2))["vibrato"]
            self.assertAlmostEqual(v["rate"], hz, delta=.2)
            self.assertAlmostEqual(v["depth"], wide, delta=.12 * wide + .02)
            self.assertAlmostEqual(v["wait"], .26, delta=.08)
            self.assertGreater(v["often"], .75)

    def test_recto(self):
        v = manner.measure(tomas(depth=0))["vibrato"]
        self.assertEqual(v["n"], 0)
        self.assertGreater(v["longs"], 20)
        r = manner.aplicar(manner.measure(tomas(depth=0)), POP)
        self.assertTrue(all(x[2] == 0 for x in r["own"]["longs"]))  # copia notas rectas

    def test_pasos(self):
        for t in (.03, .06, .10, .15):
            self.assertAlmostEqual(manner.measure(tomas(slide=t, depth=0))["slide"]["time"], t, delta=.15 * t + .003)

    def test_ataques_y_finales(self):
        a = manner.measure(tomas(scoop=1.6, scoop_t=.05, depth=0))["attack"]
        self.assertGreater(a["often"], .7)
        self.assertAlmostEqual(a["deep"], 1.6, delta=.35)
        self.assertLess(manner.measure(tomas(depth=0))["attack"]["often"], .2)
        r = manner.measure(tomas(fall=2.0, fall_t=.08, depth=0))["release"]
        self.assertGreater(r["often"], .8)
        self.assertAlmostEqual(r["deep"], 1.7, delta=.4)

    def test_el_vibrato_no_es_una_caida(self):
        """La última media vuelta de un vibrato ancho no cuenta como final que cae ni que sube; una caída de verdad, con vibrato o sin él, sí."""
        wide = manner.measure(tomas(depth=1.1, delay=.1, lines=24))["release"]
        self.assertNotIn("n", wide)  # todos sus finales llevan vibrato
        self.assertLess(wide["wave"]["often"], .15)
        both = manner.measure(tomas(depth=.6, fall=1.6, lines=24))["release"]["wave"]
        self.assertGreater(both["often"], .8)
        self.assertAlmostEqual(both["deep"], 1.6, delta=.4)
        straight = manner.measure(tomas(depth=0, fall=1.6, lines=24))["release"]
        self.assertGreater(straight["often"], .7)
        self.assertNotIn("wave", straight)
        own = manner.aplicar(manner.measure(tomas(depth=.6, fall=1.6, lines=24)), POP)["own"]
        self.assertGreater(own["trust"]["sinks"], .5)
        self.assertNotIn("ends", own)

    def test_afinacion(self):
        real = manner.heard_tune(manner.measure(tomas(off=.2, wander=.09, slide=.08, depth=0)))
        hard = manner.heard_tune(manner.measure(tomas(off=0, wander=.004, slide=.014, depth=0)))
        self.assertLess(real, .3)
        self.assertGreater(hard, .8)

    def test_nada_que_medir(self):
        zero = np.zeros(500)
        for takes in ([], [{"x": np.zeros(80000, np.float32), "f0": zero}], [{"x": np.zeros(100, np.float32), "f0": np.zeros(1)}],
                      [{"x": np.random.default_rng(0).standard_normal(80000).astype(np.float32) * .1, "f0": zero}],
                      [{"x": np.zeros(80000, np.float32), "f0": np.full(500, 200.0)}], [{"x": np.zeros(0, np.float32), "f0": np.zeros(0)}]):
            d = manner.measure(takes)
            json.dumps(d)
            r = manner.aplicar(d, POP)
            self.assertEqual({k: v for k, v in r["style"].items() if k != "vibrato"}, {k: v for k, v in POP.items() if k != "vibrato"})

    def test_poca_voz(self):
        """Con una sola frase casi manda la regla; con muchas, la persona."""
        t = tomas(rate=6.8, depth=1.2, lines=16)
        few, many = manner.aplicar(manner.measure(t[:1]), POP), manner.aplicar(manner.measure(t), POP)
        self.assertLess(((few["own"] or {}).get("trust") or {}).get("longs", 0), .45)
        self.assertGreater(many["own"]["trust"]["longs"], .8)
        self.assertGreater(np.median([x[2] for x in many["own"]["longs"] if x[2]]), 1.0)

    def test_afinado_pero_vivo(self):
        """A quien canta sin corrector no se le pone el del trap; quien ya lo lleva, se lo queda."""
        trap = dict(POP, tune=.85)
        self.assertLess(manner.aplicar(manner.measure(tomas(off=.2, wander=.09, slide=.08, depth=0)), trap)["style"]["tune"], .55)
        self.assertGreater(manner.aplicar(manner.measure(tomas(off=0, wander=.004, slide=.014, depth=0)), POP)["style"]["tune"], .75)

    def test_lo_pedido_manda(self):
        r = manner.aplicar(manner.measure(tomas(off=.2, wander=.09, depth=0)), dict(POP, tune=.85), asked=("tune",))
        self.assertEqual(r["style"]["tune"], .85)

    def test_el_autotune_lo_elige_la_persona(self):
        """En sus canciones ya se oye un corrector duro. Si se pide menos, se oye menos; si se pide mucho, las notas largas no ondulan; y cada valor suena
        distinto. Antes los cuatro daban el mismo audio."""
        from surge_voice import guide as gd
        duro = manner.measure(tomas(depth=.5, share=1, scoop=.5, off=.004, wander=.006, slide=.018, lines=25))
        self.assertGreater(manner.heard_tune(duro), .9)
        syl, at = [], 1.0
        for i, (size, m) in enumerate(((.3, 60), (.3, 63), (1.4, 60), (.3, 62), (.3, 58), (1.4, 62))):
            syl.append({"text": "la", "word": i, "phones": ["l", "a"], "stress": i % 2 == 0, "core": 1, "notes": [{"t": at, "d": size, "midi": m, "vel": .75}]})
            at += size
        t, salen = np.arange(.5, at + .3, .01), {}
        for tune in (.1, .35, .9, 1.0):
            how = manner.aplicar(duro, dict(POP, tune=tune), asked=("tune",))
            st = ex.Style.read(dict(how["style"], own=how["own"]))
            line = ex.humanize(ex.read_syllables({"syllables": syl}), st, "sung", np.random.default_rng(5))
            f = ex.pitch(line, gd.timing(line), t, st, "sung", np.random.default_rng(5), same=3)
            m = np.where(f > 0, manner.to_midi(np.maximum(f, 1)), np.nan)
            salen[tune] = m, np.nanmax(m[(t > 2.2) & (t < 2.9)]) - np.nanmin(m[(t > 2.2) & (t < 2.9)])
        for a, b in ((.1, .35), (.35, .9), (.9, 1.0)):
            self.assertGreater(np.nanmax(np.abs(salen[a][0] - salen[b][0])), .05, (a, b))
        self.assertLess(salen[1.0][1], .03, "con mucho autotune, la nota larga va recta")
        self.assertGreater(salen[.1][1], .3, "sin él, ondula como ella")
        # A quien canta natural, pedirlo natural no le quita sus pasos.
        suyo = manner.aplicar(manner.measure(tomas(off=.12, wander=.06, slide=.09, lines=25)), dict(POP, tune=.1), asked=("tune",))["own"]
        self.assertTrue(suyo["slides"] and "off" in suyo and "tune" not in suyo)

    def test_json_sin_nan(self):
        """Con cualquier cosa que le llegue, el JSON tiene que poder leerse en otro programa."""
        rng = np.random.default_rng(3)
        for k in range(12):
            n = int(rng.integers(40, 900))
            f0 = np.where(ndimage.uniform_filter1d(rng.random(n), 9) > .47, 200 * 2 ** (np.cumsum(rng.normal(0, .05, n)) / 12), 0)
            got = manner.measure([{"x": None, "f0": f0, "level": -20 - 30 * rng.random(n), "syl": [(i, i + 5, i + 12) for i in range(0, n - 12, 25)], "src": 0, "at": 0.0} for _ in range(4)])
            json.dumps(got, allow_nan=False)
            json.dumps(manner.aplicar(got, POP), allow_nan=False)

    def test_perfil_estropeado(self):
        """Un perfil con cualquier valor cambiado por basura no impide cantar: o se usa lo que vale o se canta como siempre."""
        good = manner.measure(tomas(off=.1, scoop=1.0, fall=1.0, depth=.6, share=.5, lines=16))
        spots, r = [], np.random.default_rng(0)

        def walk(v, path):
            for k in v if isinstance(v, dict) else range(len(v)) if isinstance(v, list) else ():
                spots.append(path + [k])
                walk(v[k], path + [k])
        walk(good, [])
        for path in spots:
            for junk in (None, "x", -1, 1e300, float("nan"), float("inf"), [], {}, [["a"]], True):
                if r.random() > .25:
                    continue
                bad = json.loads(json.dumps(good))
                at = bad
                for k in path[:-1]:
                    at = at[k]
                at[path[-1]] = junk
                got = manner.aplicar(bad, POP)
                ex.Style.read(dict(got["style"], own=got["own"]))
        self.assertGreater(len(spots), 200)

    def test_en_palabras(self):
        """Lo que se ensena en la ficha de la voz: frases que entiende cualquiera, con sus notas y sus comas."""
        rap = {"format": 1, "seconds": 200, "kind": {"sung": 0, "melodic": .02, "spoken": .98}, "pace": {"spoken": {"rate": 6.44, "fast": 7.6, "n": 900}},
               "tuning": {"off": .4, "n": 60, "still": .02}, "slide": {"n": 3, "time": .02}}
        self.assertEqual(manner.told(rap)["words"][0], "Rapea deprisa: 6,4 sílabas por segundo.")
        canta = {"format": 1, "seconds": 120, "kind": {"sung": 1, "melodic": 0, "spoken": 0}, "pace": {"sung": {"rate": 1.6, "fast": 2.2, "n": 180}},
                 "range": {"low": 48, "from": 52, "mid": 54, "to": 57, "high": 61, "top": 61.9, "bottom": 47, "seconds": 105},
                 "vibrato": {"n": 42, "longs": 71, "often": .592, "rate": 5.39, "depth": .9, "depth_sd": .1, "rate_sd": .2}, "slide": {"n": 102, "time": .09}}
        w = manner.told(canta)["words"]
        self.assertEqual(w[:3], ["Donde más canta: de Mi3 a La3. La nota larga más aguda: Re4.", "Pone vibrato en 6 de cada 10 notas largas, marcado: 5,4 ondas por segundo.",
                                 "Arrastra el paso de una nota a otra."])
        self.assertNotIn("words", canta, "no se toca el perfil que le dan")
        self.assertEqual(manner.told({"format": 1, "seconds": 0})["words"], [])

    def test_json_pequeno(self):
        self.assertLess(len(json.dumps(manner.measure(tomas()))), 4500)


class Pulso(unittest.TestCase):
    def test_retraso(self):
        """Una voz que va 25 ms detrás del pulso, con 12 ms de vaivén."""
        r, beat = np.random.default_rng(2), 60 / 92
        g = .4 + np.arange(80) * beat
        at = np.sort(r.choice(np.arange(8, 300), 160, replace=False)) * beat / 4 + .4 + .025 + r.normal(0, .012, 160)
        t = manner.Take(None, np.where(np.arange(6000) >= 0, 200.0, 0), 0, 0.0, np.full(6000, -20.0), [])
        t.phrases = [{"a": 0, "b": 6000, "syl": [(x * 100 - .5, 0, 0) for x in at]}]
        d = manner._against([t], {0: g})
        self.assertAlmostEqual(d["lag"], .025, delta=.004)
        self.assertAlmostEqual(d["sway"], .012, delta=.004)

    def test_tempo(self):
        """Una batería a 95: el pulso sale a menos de 5 ms de donde está. Y un ruido no tiene pulso."""
        r, sr, beat = np.random.default_rng(0), 16000, 60 / 95
        x = .002 * r.standard_normal(40 * sr)
        t = np.arange(4000) / sr
        for k in range(int(39 / beat * 2)):
            a = int((.3 + k * beat / 2) * sr)
            x[a:a + 4000] += (np.sin(2 * np.pi * 60 * t) * np.exp(-t * 18) if k % 2 == 0 else .4 * r.standard_normal(4000) * np.exp(-t * 60))
        g = manner.pulse(manner.hits(x.astype(np.float32)))
        self.assertAlmostEqual(np.median(np.diff(g)), beat, delta=.002)
        off = (g - .3) / (beat / 2)
        self.assertLess(np.abs(off - np.round(off)).max() * beat / 2, .005)
        noise = np.convolve(r.standard_normal(40 * sr), np.ones(200) / 200, "same").astype(np.float32)
        self.assertEqual(len(manner.pulse(manner.hits(noise))), 0)
        # A trozos, como se escucha un directo de tres horas, sale lo mismo.
        ear, r, k = manner.Hits(), np.random.default_rng(1), 0
        while k < len(x):
            n = int(r.choice([1, 159, 480, 7001, 480000]))
            ear.feed(x[k:k + n].astype(np.float32))
            k += n
        self.assertTrue(np.array_equal(ear.done(), manner.hits(x.astype(np.float32))))


class Entrenamiento(unittest.TestCase):
    def test_frases_enteras(self):
        """Los trozos del dataset vuelven a ser la frase de la que salieron, con su volumen, y se sabe de qué canción y segundo era."""
        from surge_voice.audio_io import write_wav_float
        r = np.random.default_rng(1)
        x = (np.sin(2 * np.pi * 220 * np.arange(int(8.6 * 16000)) / 16000) * np.linspace(.05, .4, int(8.6 * 16000)) + .001 * r.standard_normal(int(8.6 * 16000))).astype(np.float32)
        with tempfile.TemporaryDirectory() as d:
            for k in ("1_16k", "2b_f0nsf"):
                os.makedirs(os.path.join(d, "dataset", k))
            ids, f0 = [], 220 + np.arange(860) / 10.0
            for i, (a, b) in enumerate(((0, 3.7), (3.4, 7.1), (6.8, 8.6))):
                y = x[int(a * 16000):int(b * 16000)]
                ids.append("001_004_%02d" % i)
                write_wav_float(os.path.join(d, "dataset", "1_16k", ids[-1] + ".wav"), y / np.abs(y).max() * .675 + .25 * y, 16000)
                np.save(os.path.join(d, "dataset", "2b_f0nsf", ids[-1] + ".npy"), f0[int(a * 100):int(b * 100)].astype(np.float32))
            os.makedirs(os.path.join(d, "auto", "elegidas"))
            os.makedirs(os.path.join(d, "auto", "niveles"))
            with open(os.path.join(d, "auto", "elegidas", "mapa.json"), "w") as f:
                json.dump([[1, 0.0, 7, 12.0, 5.0], [1, 5.55, 7, 40.0, 9.0]], f)
            env = np.zeros(4000, np.uint8)
            env[::50] = 200
            np.save(os.path.join(d, "auto", "niveles", "007_golpes.npy"), env)
            where, pulses, heard = manner.places(d, {"chunks": {"1_4": 5.75}})
            self.assertEqual(where[1, 4][0], 7)
            self.assertAlmostEqual(where[1, 4][1], 40.2, delta=.01)
            self.assertAlmostEqual(np.median(np.diff(pulses[7])), .5, delta=.51)
            self.assertEqual((list(heard), heard[7]["env"].tolist(), heard[7]["bpm"]), ([7], env.tolist(), None))
            t = manner.takes_of(os.path.join(d, "dataset"), ids, where)
            open(os.path.join(d, "auto", "niveles", "007_golpes.npy"), "w").close()  # un apagón lo dejó vacío: sin el pulso, y las frases siguen en su sitio
            self.assertEqual(manner.places(d, {"chunks": {"1_4": 5.75}}), (where, {}, {7: {"bpm": None}}))
        self.assertEqual(len(t), 1)
        self.assertEqual(t[0]["src"], 7)
        n = min(len(t[0]["x"]), len(x))
        self.assertGreater(n, 8.5 * 16000)
        self.assertLess(np.abs(t[0]["x"][:n] - x[:n]).max(), .002)
        self.assertLess(np.abs(t[0]["f0"][:850] - f0[:850]).max(), .01)


class Voces(unittest.TestCase):
    def test_las_voces_de_una_linea_copian_lo_mismo(self):
        """El doble y los coros van juntos: si la principal deja caer el final, caen todas. Cada una por su cuenta, media canción iban separadas."""
        from surge_voice import singer
        perfil = manner.measure(tomas(lines=25, depth=0, scoop=1, fall=1))
        perfil["release"].update(n=900, wave=None, like=[[3.0, .1], [0.0, .1]])
        perfil["attack"].update(n=900, like=[[2.0, .08], [0.0, .05]])
        lines = lambda up: [{"id": "l%d" % k, "text": "la la", "delivery": "sung", "syllables": [
            {"text": "la", "word": i, "phones": ["l", "a"], "stress": True, "core": 1, "notes": [{"t": 1 + 4 * k + .5 * i, "d": .5, "midi": 60 + up, "vel": .75}]} for i in range(3)]} for k in range(24)]
        req = {"seed": 4, "manner": perfil, "style": POP, "parts": [{"id": p, "role": r, "output": "/nada/%s.wav" % p, "lines": lines(up)} for p, r, up in
                                                                    (("principal", "lead", 0), ("doble", "double", 0), ("tercera", "harmony", 4), ("quinta", "harmony", 7))]}
        got = {}
        for x in singer.Singer(req, lambda **k: None).lines:
            on = np.flatnonzero(x.pitch > 0)
            m = manner.to_midi(x.pitch[on]) - {"tercera": 64, "quinta": 67}.get(x.part, 60)
            got.setdefault(x.part, []).append((m[-1] < -1.2, m[2] < -.8))
        for k in (0, 1):  # el final y el ataque: unas veces de una manera y otras de otra, pero todas a la vez
            v = [[bool(line[k]) for line in part] for part in got.values()]
            self.assertTrue(4 <= sum(v[0]) <= 20, v[0])
            self.assertTrue(all(q == v[0] for q in v), v)


class Expresion(unittest.TestCase):
    def test_limites(self):
        m = ex.Manner.read({"lag": 99, "off": float("nan"), "still": "x", "raro": 1, "longs": [[1, 5.5, 99, .1, .2], [1, 2], "a", [1, 5, None, 0, 0]], "trust": {"longs": 7, "x": 1}})
        self.assertEqual((m.lag, m.off, m.still, m.longs, m.trust), (.06, None, None, ((1, 5.5, 1.6, .1, .2),), {"longs": 1.0}))
        for nothing in ({}, {"trust": {"longs": 1}}, {"longs": []}, {"longs": 3}):
            self.assertIsNone(ex.Manner.read(nothing))
        self.assertIsNone(ex.Style.read({"own": "nada"}).own)

    def test_lo_copiado_se_vuelve_a_medir(self):
        """Lo que canta copiando a alguien, medido otra vez, da lo que se le había medido a esa persona."""
        from surge_voice import guide as gd
        own = {"starts": [[1.0, .04]], "ends": [[1.2, .05]], "slides": [[3, .08, .1]], "longs": [[1, 5.5, .6, .2, .1]], "off": 0.0, "still": .03, "trust": {}}
        st, takes = ex.Style.read(dict(POP, tune=.2, own=own)), []
        for k in range(14):
            at, syl = 1.0, []
            for i in range(6):
                size = 1.0 if i == 2 else .34
                syl.append({"text": "a", "word": i, "phones": ["a"], "stress": True, "core": 0, "notes": [{"t": at, "d": size, "midi": 60 + 3 * ((i + k) & 1), "vel": .75}]})
                at += size
            rng = np.random.default_rng(k)
            line = ex.humanize(ex.read_syllables({"syllables": syl}), st, "sung", rng)
            t = np.arange(.5, at + .6, .01) + .005
            f0 = ex.pitch(line, gd.timing(line), t, st, "sung", rng)
            marks = [(int((s["notes"][0][0] - .5) * 100), int((s["notes"][0][0] - .4) * 100), int((s["notes"][0][1] - .5) * 100)) for s in line]
            takes.append({"x": None, "f0": f0, "level": np.where(f0 > 0, -20.0, -90.0), "syl": marks, "src": 0, "at": 20.0 * k})
        p = manner.measure(takes)
        self.assertAlmostEqual(np.median([r[0] for r in p["attack"]["like"]]), 1.0, delta=.2)
        self.assertAlmostEqual(np.median([r[0] for r in p["release"]["like"]]), 1.4, delta=.3)  # aquí el final no se apaga: se oye entero, un poco más hondo
        self.assertAlmostEqual(p["slide"]["time"], .08, delta=.02)
        self.assertAlmostEqual(p["vibrato"]["rate"], 5.5, delta=.15)
        self.assertAlmostEqual(p["vibrato"]["depth"], .6, delta=.1)

    def test_el_vibrato_cabe_en_el_genero(self):
        """Quien canta baladas con un vibrato muy ancho, en un trap lo lleva más recogido; y quien lo lleva pequeño, el suyo en todas partes."""
        def ancho(suyo, genero):
            n = {"a": 1.0, "b": 3.0, "last": False}
            t = np.arange(1.0, 3.0, .01)
            return np.abs(ex._own_vibrato(t, n, (2.0, 5.5, suyo, 0.0, .1), 2.0, ex.Style.read({"vibrato": genero}), np.random.default_rng(1))).max()
        self.assertAlmostEqual(ancho(1.4, .15), .645, delta=.02)
        self.assertAlmostEqual(ancho(1.4, .6), 1.23, delta=.02)
        for genero in (.15, .6):
            self.assertAlmostEqual(ancho(.4, genero), .4, delta=.01)

    def test_curva_valida(self):
        """Con cualquier perfil, por raro que sea, el tono sale finito y a menos de tres semitonos de su nota."""
        line = {"syllables": [{"text": "a", "word": i, "phones": ["l", "a"], "stress": i % 2 == 0, "core": 1, "notes": [{"t": 1 + .55 * i, "d": .54, "midi": 57 + 2 * (i % 3), "vel": .7}]} for i in range(8)]}
        from surge_voice import guide as gd
        r = np.random.default_rng(4)
        for k in range(40):
            own = {n: [[float(r.uniform(lo, hi)) for lo, hi in ex.SHAPES[n]] for _ in range(5)] for n in ex.SHAPES}
            own.update({n: float(r.uniform(*lim)) for n, lim in ex.LIMITS.items()})
            st = ex.Style.read(dict(POP, own=own))
            for how in ("sung", "melodic", "spoken"):
                syl = ex.humanize(ex.read_syllables(line), st, how, np.random.default_rng(k))
                pc = gd.timing(syl)
                t = np.arange(.5, 6, .01)
                f = ex.pitch(syl, pc, t, st, how, np.random.default_rng(k))
                self.assertTrue(np.isfinite(f).all())
                self.assertTrue(np.isfinite(ex.strength(syl, pc, t, st, how, np.random.default_rng(k))).all())
                if how != "spoken":
                    self.assertLess(np.abs(manner.to_midi(f[f > 0]) - 59).max(), 9)


if __name__ == "__main__":
    unittest.main()
