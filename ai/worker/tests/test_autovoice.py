"""Pruebas de la voz automatica: el recorrido entero, las paradas, las preguntas y el permiso (python -m unittest desde ai/worker).

La limpieza, las frases y el estado en disco son los de verdad, con voces sinteticas. Los modelos se sustituyen por
Herramientas, que deja en el disco lo mismo que ellos. El entrenador y el exportador de verdad se prueban en
test_commands_auto.py."""
import contextlib
import errno
import hashlib
import json
import math
import os
import shutil
import sys
import tempfile
import types
import unittest
from collections import Counter
from unittest import mock

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")  # con mas hilos, las matrices pequenas van mucho mas lentas

import numpy as np  # noqa: E402
import torch  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

import senales_auto as sa  # noqa: E402
from surge_voice import autobase, autovoice, clean, pick  # noqa: E402
from surge_voice.audio_io import write_wav_float  # noqa: E402
from surge_voice.autobase import UserError  # noqa: E402
from surge_voice.wavstream import WavReader, WavWriter, wav_info  # noqa: E402

SR = 24000
PERMISO = {"basis": "own", "voice_owner": "Ana", "confirmed": True, "date": "2026-01-15"}
CLAVES = {"event", "phase", "phase_label", "phase_index", "phases", "value", "phase_value", "eta_seconds", "eta_text", "eta_is_max", "message", "sources",
          "good_seconds", "goal_seconds"}


class Apagon(BaseException):
    """Lo que ve el programa si se corta la luz: nada mas se ejecuta."""


class Herramientas:
    """Modelos de mentira con el mismo contrato que WorkerTools."""

    def __init__(self, al_emitir=None):
        self.eventos, self.cuenta, self.al_emitir = [], Counter(), al_emitir
        self.con_separador, self.separador_listo, self.sep = True, True, sa.Separador()
        self.nombre_separador = "htdemucs"

    def emit(self, **ev):
        json.dumps(ev)  # todo evento tiene que poder viajar
        self.eventos.append(ev)
        if self.al_emitir:
            self.al_emitir(ev)

    def log(self, text):
        self.cuenta["registro"] += 1

    def quit(self, ev):
        raise AssertionError("no se ha pedido cancelar")

    def check_ready(self):
        pass

    def stems_ready(self):
        return self.separador_listo

    def stems_mb(self):
        return 80

    def stems_notice(self):
        return "Hace falta bajar el modelo que separa la voz."

    def allow_stems(self):
        self.con_separador = True

    def can_separate(self):
        return self.con_separador

    def fetch(self, say, with_stems):
        if with_stems and not self.separador_listo:
            self.cuenta["descarga"] += 1
            say("Descargando.", 0.5)
            self.separador_listo = True

    def signature(self):
        return "prueba"

    def separator_name(self):
        return self.nombre_separador

    def default_batch(self):
        return 4

    def checkpoint_bytes(self, run_dir):
        return 1e6

    def download_bytes(self, stems=True):
        return 0

    def separator(self, progress=None):
        if not self.con_separador:
            return None

        def separate(x, sr):
            if progress:
                progress(0.5)
            return self.sep.separate(x, sr)

        return types.SimpleNamespace(separate=separate)

    def time_separation(self):
        self.cuenta["cronometro"] += 1
        return 0.02

    def time_features(self):
        return 0.01, 0.001

    def time_training(self, batch, sr_name):
        return {"step": 0.002, "train_load": 0.01, "epoch_extra": 0.001, "epoch_piece": 0.0001}

    def make_dataset(self, files, sr_name, out, ds, save, step, stop):
        if not ds.get("ids"):
            seg = sum(wav_info(f)["seconds"] for f in files)
            ds.update(ids=["%03d" % i for i in range(max(1, int(seg / 3.4)))], report={}, featured=0)
            save()
        while ds["featured"] < len(ds["ids"]):
            stop.check()
            ds["featured"] = min(len(ds["ids"]), ds["featured"] + 4)
            self.cuenta["analizadas"] += 4
            save()
            step(ds["featured"] / len(ds["ids"]))
        with open(os.path.join(out, "dataset.json"), "w") as f:
            json.dump({"sample_rate": sr_name}, f)
        return {"train_pieces": len(ds["ids"])}

    def train(self, req, on_event):
        ck = os.path.join(req["run_dir"], "checkpoints", "latest.pt")
        os.makedirs(os.path.dirname(ck), exist_ok=True)
        n = autobase.read_json(os.path.join(req["run_dir"], "auto.json"))["dataset"]["report"]["train_pieces"]
        steps = math.ceil(n / req["batch_size"])
        done = autobase.read_json(ck)["done"] if req["resume"] else 0
        while done < steps * req["epochs"]:
            done += 1
            self.cuenta["pasos"] += 1
            ep, st = (done - 1) // steps + 1, (done - 1) % steps + 1
            on_event({"event": "step", "epoch": ep, "epochs": req["epochs"], "step": st, "steps": steps, "global_step": done, "sec_per_step": 0.002, "loss_mel": 1.0})
            if st == steps:
                on_event({"event": "epoch", "epoch": ep, "seconds": 0.002 * steps, "val_mel": 0.5, "best": ep == 1, "best_epoch": 1, **({"preview": "x.wav"} if ep == 1 else {})})
            if st == steps or os.path.exists(req["pause_file"]):
                with open(ck, "w") as f:
                    json.dump({"done": done}, f)
            if os.path.exists(req["pause_file"]):
                os.remove(req["pause_file"])
                return "paused"
        return "done"

    def export(self, req, on_event):
        self.cuenta["exportar"] += 1
        on_event({"event": "progress", "stage": "Guardando", "value": 0.5})
        with open(req["output"], "w") as f:
            json.dump(req, f)
        return {"output": req["output"], "pth": "", "index": "", "epochs": 2, "manner": ["Afinación: natural."]}


def huella(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest(), os.stat(path).st_mtime_ns


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        """Los audios se hacen una vez: Ana limpia, Ana con musica debajo (estereo) y Leo."""
        cls.t = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.t.cleanup)
        cls.a = {}
        ana, ana2 = sa.voz(70, SR, tono=195, garganta=1.15, semilla=1)[0], sa.voz(70, SR, tono=195, garganta=1.15, semilla=2)[0]
        _, puesto = sa.suma(ana2, sa.musica(70, SR), 10)
        for nombre, x in (("ana", ana), ("ana con musica", sa.con_musica(ana2, puesto)), ("leo", sa.voz(80, SR, tono=105, semilla=3)[0]), ("corta", ana[: 50 * SR])):
            cls.a[nombre] = os.path.join(cls.t.name, nombre + ".wav")
            with WavWriter(cls.a[nombre], SR, 1 if x.ndim == 1 else 2) as w:
                w.write(x.T)
        cls.a["rota"] = os.path.join(cls.t.name, "rota.wav")
        with open(cls.a["rota"], "w") as f:
            f.write("nada")

    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.d = os.path.join(d.name, "Mi voz")
        self.pausa = os.path.join(d.name, "pausa")
        for modulo, nombre, f in sa.PUROS:
            p = mock.patch.object(modulo, nombre, f)
            p.start()
            self.addCleanup(p.stop)

    def pide(self, fuentes=("ana", "ana con musica"), **kw):
        r = {"run_dir": self.d, "sources": [{"path": self.a[f], "id": f} for f in fuentes], "quality": "fast", "minutes": 1, "epochs": 2, "name": "Ana",
             "consent": PERMISO, "answer": {"more_audio": "continue"}, "pause_file": self.pausa}
        r.update(kw)
        return r

    def corre(self, req, tools=None, cronometra=False):
        """cronometra: medir de verdad lo que tarda la limpieza (unos segundos), en vez de darlo por sabido."""
        self.h = tools or Herramientas()
        self.cuenta_bloques = Counter()
        limpia = autovoice.AutoVoice._clean_block

        def espia(auto, s, b, step):
            limpia(auto, s, b, step)
            self.cuenta_bloques[(s["id"], b)] += 1

        mide = autovoice.time_cleaning if cronometra else lambda: (0.02, 0.05)
        with mock.patch.object(autovoice.AutoVoice, "_clean_block", espia), mock.patch.multiple(autovoice, time_cleaning=mide, EVENT_GAP=0):
            self.vivo = autovoice.AutoVoice(req, self.h)
            return self.vivo.run()

    def estado(self):
        with open(os.path.join(self.d, "auto.json")) as f:
            return json.load(f)


    def a_medias(self, fuentes=("ana",), tools=Herramientas, **kw):
        """Entrena y pausa a la mitad. Devuelve los pasos dados."""
        def aviso(ev):
            if ev["event"] == "auto" and ev["phase"] == "train" and ev["phase_value"] >= 0.5:
                open(self.pausa, "w").close()

        r = self.corre(self.pide(fuentes, minutes=0.6, epochs=4, **kw), tools(aviso))
        self.assertEqual((r["status"], r["phase"]), ("paused", "train"))
        self.assertGreater(self.h.cuenta["pasos"], 0)
        return self.h.cuenta["pasos"]

    @staticmethod
    def bueno(al_emitir=None):
        """Con el separador nuevo, que ademas sabe quitar la reverb."""
        h = Herramientas(al_emitir)
        h.nombre_separador = "roformer"
        return h

    def vieja(self, clave="de antes"):
        """La carpeta, como la habria dejado la 1.14: sin separador ni version por audio, y con las respuestas por numero de frase."""
        e = self.estado()
        for k in ("separator", "restart"):
            e.pop(k, None)
        e["clean"] = 2
        for a in e["sources"] + e["parked"]:
            for k in ("clean", "with"):
                a.pop(k, None)
            a["key"] = clave
        sp = e.get("speaker") or {}
        sp.pop("out", None)
        for c, rs in (sp.get("refs") or {}).items():
            sp["refs"][c] = [":".join(r.split(":")[:3]) for r in rs]
        with open(os.path.join(self.d, "auto.json"), "w") as g:
            json.dump(e, g)
        d = os.path.join(self.d, "auto", "frases")
        for n in os.listdir(d):
            b = dict(autobase.read_json(os.path.join(d, n)), key=clave)
            with open(os.path.join(d, n), "w") as g:
                json.dump(b, g)


class RecorridoTest(Base):
    def test_de_principio_a_fin(self):
        antes = {f: huella(self.a[f]) for f in ("ana", "ana con musica", "rota")}
        r = self.corre(self.pide(("ana", "rota", "ana con musica"), quality="Rápida"), cronometra=True)
        self.assertEqual(r["status"], "done")
        self.assertTrue(os.path.isfile(r["output"]) and r["output"].endswith(os.path.join("export", "Ana.surgevoice")))
        ev = [e for e in self.h.eventos if e["event"] == "auto"]
        self.assertTrue(all(CLAVES <= set(e) for e in ev))
        orden = [e["phase_index"] for e in ev]
        self.assertEqual(sorted(set(orden)), [1, 2, 3, 4, 5, 6, 7])
        self.assertEqual([p for p, q in zip(orden, orden[1:]) if q < p], [])  # con una sola persona no se vuelve atras
        v = [e["value"] for e in ev]
        self.assertEqual(v, sorted(v))
        self.assertTrue(all(0 <= x <= 1 for x in v))
        self.assertTrue(all((e["eta_seconds"] is None) == (e["eta_text"] == "Calculando cuánto va a tardar.") for e in ev))
        self.assertTrue(all(e["eta_seconds"] is not None for e in ev if e["phase"] != "measure"))
        # El audio roto se aparta con su motivo y los demas siguen.
        s = {x["id"]: x for x in r["sources"]}
        self.assertEqual((s["rota"]["state"], s["rota"]["note"]), ("failed", "No se puede leer: no es un archivo WAV. Vuelve a descargarlo o conviértelo a WAV."))
        self.assertEqual(set(r["by_source"]), {"ana", "ana con musica"})
        self.assertIn("música", s["ana con musica"]["note"])
        # Los originales siguen igual.
        self.assertEqual(antes, {f: huella(self.a[f]) for f in antes})
        # El permiso: entero en auto.json y, dentro del modelo, con los campos que la app ya leia.
        e = self.estado()
        self.assertEqual(e["consent"], PERMISO)
        with open(r["output"]) as f:
            c = json.load(f)["consent"]
        self.assertEqual((c["basis"], c["voice_owner"], c["own_voice"], c["authorized"], c["confirmed_at"]), ("own", "Ana", True, False, "2026-01-15"))
        # Lo estimado contra lo que ha tardado.
        self.assertGreater(r["timing"]["estimated_seconds"], 0)
        dicho = 100 * (r["timing"]["estimated_seconds"] / r["timing"]["actual_seconds"] - 1)
        self.assertAlmostEqual(r["timing"]["error_percent"], dicho, delta=2 + 0.05 * abs(dicho))
        self.assertEqual(set(r["timing"]["by_phase"]), set(autovoice.PHASE_NAMES))

        # Pedir lo mismo otra vez no repite nada.
        r2 = self.corre(self.pide(("ana", "rota", "ana con musica"), quality="Rápida"))
        self.assertEqual((r2["status"], r2["output"]), ("done", r["output"]))
        self.assertEqual((self.cuenta_bloques, self.h.cuenta["pasos"], self.h.cuenta["exportar"], self.h.cuenta["cronometro"]), (Counter(), 0, 0, 0))

    def totales(self):
        return [e["value"] for e in self.h.eventos if e["event"] == "auto"]

    def test_pausar_en_cada_fase_y_seguir_donde_estaba(self):
        entera = self.corre(self.pide())
        pasos, bloques = self.h.cuenta["pasos"], sum(self.cuenta_bloques.values())
        elegidas = self.estado()["selection"]["key"]
        for fase in autovoice.PHASE_NAMES[:-1]:
            shutil.rmtree(self.d)
            pedida = []

            def aviso(ev, fase=fase, pedida=pedida):
                if ev["event"] == "auto" and ev["phase"] == fase and ev["phase_value"] >= (0.3 if fase != "pick" else 0.0) and not pedida:
                    pedida.append(ev["phase_value"])
                    open(self.pausa, "w").close()

            with self.subTest(fase=fase):
                r = self.corre(self.pide(), Herramientas(aviso))
                self.assertEqual((r["status"], r["phase"]), ("paused", fase))
                self.assertFalse(os.path.exists(self.pausa), "el aviso de pausa tiene que desaparecer")
                hechos, dados, iba = self.cuenta_bloques, self.h.cuenta["pasos"], self.totales()[-1]
                r = self.corre(self.pide())
                self.assertGreaterEqual(self.totales()[0], iba, "al seguir, el total no puede volver atras")
                self.assertEqual((r["status"], r["voice_seconds"]), ("done", entera["voice_seconds"]))
                self.assertEqual(self.estado()["selection"]["key"], elegidas)
                self.assertEqual(hechos & self.cuenta_bloques, Counter(), "un bloque terminado se ha vuelto a limpiar")
                self.assertEqual(sum((hechos + self.cuenta_bloques).values()), bloques)
                self.assertEqual(dados + self.h.cuenta["pasos"], pasos, "se han repetido pasos de entrenamiento")

    def test_un_apagon_en_cualquier_momento(self):
        """Se corta justo antes o justo despues de cada cambio en el disco (de uno en uno, saltando)."""
        cambia, n = autobase.replace, [0]

        def contada(tmp, path, corte=None, despues=False):
            n[0] += 1
            if n[0] == corte and not despues:
                raise Apagon()
            cambia(tmp, path)
            if n[0] == corte:
                raise Apagon()

        def con(corte, despues):
            n[0] = 0
            f = lambda tmp, path: contada(tmp, path, corte, despues)
            return mock.patch.multiple(autobase, replace=f), mock.patch.multiple(autovoice, replace=f)

        a, b = con(None, False)
        with a, b:
            entera = self.corre(self.pide())
        total, clave = n[0], self.estado()["selection"]["key"]
        self.assertGreater(total, 12)
        for corte in range(1, total + 1, max(1, total // 9)):
            for despues in (False, True):
                shutil.rmtree(self.d)
                a, b = con(corte, despues)
                with self.subTest(corte=corte, despues=despues):
                    with a, b, self.assertRaises(Apagon):
                        self.corre(self.pide())
                    r = self.corre(self.pide())
                    self.assertEqual((r["status"], r["voice_seconds"], self.estado()["selection"]["key"]), ("done", entera["voice_seconds"], clave))
                    self.assertEqual([f for _, _, fs in os.walk(self.d) for f in fs if f.endswith(".tmp")], [])

    def test_cambiar_una_opcion_solo_rehace_ese_audio(self):
        self.corre(self.pide())
        r = self.pide()
        r["sources"][0]["noise"] = "sí"
        self.assertEqual(self.corre(r)["status"], "done")
        self.assertEqual({k[0] for k in self.cuenta_bloques}, {"ana"})
        # Quitar un audio y volver a ponerlo tampoco lo limpia otra vez.
        self.corre(dict(r, sources=r["sources"][1:]))
        self.assertEqual(self.corre(r)["status"], "done")
        self.assertEqual(self.cuenta_bloques, Counter())

    def test_mas_vueltas_sigue_el_entrenamiento(self):
        self.corre(self.pide())
        antes = self.h.cuenta["pasos"]
        self.corre(self.pide(epochs=3))
        self.assertEqual(self.h.cuenta["pasos"], antes // 2)

    def test_una_voz_terminada_mejora_con_el_audio_que_se_anade(self):
        """Aunque ya hubiera voz de sobra. La de antes sigue en su sitio hasta que termina la nueva."""
        out = os.path.join(self.d, "Ana.surgevoice")
        with mock.patch.object(autovoice, "MIN_SECONDS", 20.0):
            pide = lambda *f, **k: self.pide(f, minutes=0.6, epochs=2, output=out, **k)
            self.assertEqual(list(self.corre(pide("ana"))["by_source"]), ["ana"])
            self.assertGreater(sum(s["done"]["0"][1] for s in self.estado()["sources"]), 36 * autovoice.SPARE, "la prueba necesita voz de sobra")
            antes, vista, previsto = huella(out), [], []

            def aviso(ev):
                if ev["event"] == "auto" and ev["phase"] == "train":
                    vista.append(huella(out))
                if ev["event"] == "auto" and ev["phase"] == "clean":
                    previsto.append(self.auto_train())

            self.assertEqual(self.corre(pide("ana", "ana con musica", stop_after="analyze"))["status"], "plan")  # la ventana lo pide antes
            r = self.corre(pide("ana", "ana con musica"), Herramientas(aviso))
            self.assertEqual((r["status"], sorted(r["by_source"])), ("done", ["ana", "ana con musica"]))
            self.assertEqual({k[0] for k in self.cuenta_bloques}, {"ana con musica"}, "solo se limpia lo nuevo")
            self.assertGreater(self.h.cuenta["pasos"], 0)
            self.assertEqual(set(vista), {antes})
            self.assertNotEqual(huella(out), antes)
            self.assertEqual((huella(r["previous"]), os.path.dirname(r["previous"])), (antes, os.path.join(self.d, "anteriores")), "la anterior se guarda")
            self.assertTrue(any("anteriores" in t for t in r["tips"]), r["tips"])
            self.assertGreater(min(previsto), 0.0, "el tiempo tiene que contar con que se entrena otra vez")
            # A partir de ahi ya no se le debe nada: pedirlo otra vez no hace nada.
            r = self.corre(pide("ana", "ana con musica"))
            self.assertEqual((sum(self.cuenta_bloques.values()), self.h.cuenta["pasos"], self.h.cuenta["exportar"]), (0, 0, 0))
            self.assertIn("ya estaba entrenada con estos audios", r["tips"][0])
            self.assertFalse(any("anteriores" in t for t in r["tips"]), r["tips"])
            self.assertEqual(len(os.listdir(os.path.join(self.d, "anteriores"))), 1)

    def test_lo_que_se_anade_a_medias_no_tira_lo_entrenado(self):
        """Un enlace que fallo y ahora baja, otra calidad o quitar la musica: antes se borraba todo sin avisar y se empezaba de cero."""
        with mock.patch.object(autovoice, "MIN_SECONDS", 20.0):
            for viejo in (False, True):  # tambien uno que se dejo a medias con la version anterior, que no lo apuntaba
                with self.subTest(version_anterior=viejo):
                    shutil.rmtree(self.d, ignore_errors=True)
                    dados = self.a_medias()
                    if viejo:
                        st = self.estado()
                        for k in ("selection", "made", "quality"):
                            del st["dataset"][k]
                        with open(os.path.join(self.d, "auto.json"), "w") as g:
                            json.dump(st, g)
                    pide = lambda **k: self.pide(("ana", "ana con musica"), minutes=0.6, epochs=4, **k)
                    r = self.corre(pide())
                    todos = dados + self.h.cuenta["pasos"]
                    self.assertEqual((r["status"], list(r["by_source"]), sum(self.cuenta_bloques.values())), ("done", ["ana"], 0))
                    self.assertEqual(todos % 4, 0, "se tenia que seguir donde estaba")
                    self.assertGreater(dados, self.h.cuenta["pasos"] - 2)
                    self.assertTrue(any("donde iba" in e.get("message", "") for e in self.h.eventos if e["event"] == "notice"))
                    self.assertEqual({v["id"]: v["state"] for v in r["sources"]}["ana con musica"], "later")
                    self.assertIn("«ana con musica» no ha entrado", r["tips"][0])
                    # Al mejorarla despues si entra, y entonces se entrena otra vez.
                    r = self.corre(pide())
                    self.assertEqual((r["status"], sorted(r["by_source"])), ("done", ["ana", "ana con musica"]))
                    self.assertGreaterEqual(self.h.cuenta["pasos"], todos)

    def test_en_un_ordenador_rapido_da_mas_vueltas(self):
        for paso, veces in ((None, 1.0), (5.0, 1.0), (0.25, 2.0), (0.05, 2.5)):
            v = autovoice.AutoVoice(self.pide(quality="good", epochs=None), Herramientas())
            v.s = {"speed": {"step": paso}} if paso else {}
            self.assertEqual((v.epochs(), v.epochs("best")), (int(80 * veces), int(150 * veces)))
        self.assertEqual(autovoice.AutoVoice(self.pide(epochs=3), Herramientas()).epochs(), 3)

    def test_empezar_otra_vez_solo_si_se_pide(self):
        with mock.patch.object(autovoice, "MIN_SECONDS", 20.0):
            self.a_medias()
            r = self.corre(self.pide(("ana", "ana con musica"), quality="good", minutes=1.4, epochs=4, restart=True))
            self.assertEqual((r["status"], sorted(r["by_source"])), ("done", ["ana", "ana con musica"]))
            self.assertEqual(self.h.cuenta["pasos"] % 4, 0)
            self.assertTrue(any("empieza otra vez" in e.get("message", "") for e in self.h.eventos if e["event"] == "notice"))

    def test_mas_calidad_a_medias_son_mas_vueltas(self):
        with mock.patch.object(autovoice, "MIN_SECONDS", 20.0):
            dados = self.a_medias()
            r = self.corre(self.pide(("ana",), minutes=1.1, epochs=6))
            self.assertEqual((r["status"], (dados + self.h.cuenta["pasos"]) % 6, sum(self.cuenta_bloques.values())), ("done", 0, 0))

    def auto_train(self):
        """Lo que se calcula que tardara el entrenamiento, con lo que hay apuntado ahora."""
        return self.vivo.forecast()["train"]

    def test_una_voz_terminada_no_se_cambia_por_una_peor(self):
        r = self.corre(self.pide(quality="best", minutes=1.6, epochs=3))
        self.assertEqual(r["status"], "done")
        antes = huella(r["output"])
        self.assertEqual(self.corre(self.pide(quality="fast", stop_after="analyze"))["status"], "plan")  # preguntar cuanto tarda no la olvida
        for borra in (False, True):
            with self.subTest(sin_archivos_de_trabajo=borra):
                if borra:  # los que el LEEME dice que se pueden borrar al terminar
                    for d in ("limpias", "frases", "niveles", "elegidas", "muestras"):
                        shutil.rmtree(os.path.join(self.d, "auto", d))
                r2 = self.corre(self.pide(quality="fast"))
                self.assertEqual((r2["status"], r2["voice_seconds"], huella(r2["output"])), ("done", r["voice_seconds"], antes))
                self.assertEqual((sum(self.cuenta_bloques.values()), self.h.cuenta["pasos"], self.h.cuenta["exportar"], self.h.cuenta["cronometro"]), (0, 0, 0, 0))
                self.assertIn("más calidad («La mejor»)", r2["tips"][0])
        # Con otro audio si se entrena de nuevo, con la calidad que se pide.
        shutil.copy(self.a["ana"], os.path.join(os.path.dirname(self.d), "otra.wav"))
        r = self.pide(quality="fast")
        r["sources"].append({"path": os.path.join(os.path.dirname(self.d), "otra.wav"), "id": "otra"})
        r = self.corre(r)
        self.assertGreater(self.h.cuenta["pasos"], 0)
        self.assertIn("otra", r["by_source"])

    def test_un_audio_de_otra_persona_no_cambia_la_voz_terminada(self):
        with mock.patch.object(autovoice, "MIN_SECONDS", 20.0):
            antes = huella(self.corre(self.pide(("ana",), minutes=0.6))["output"])
            r = self.corre(self.pide(("ana", "leo"), minutes=0.6))
            self.assertEqual((r["status"], r["what"]), ("need", "speaker"))
            self.assertIn("Ha aparecido otra voz", r["message"])
            voces = next(e for e in self.h.eventos if e["event"] == "need")["speakers"]
            ella = [v["id"] for v in voces if v["chosen_before"]]
            self.assertEqual((len(voces), len(ella)), (2, 1))
            r = self.corre(self.pide(("ana", "leo"), minutes=0.6, answer={"speaker": ella, "more_audio": "continue"}))
        self.assertEqual((r["status"], self.h.cuenta["pasos"], huella(r["output"])), ("done", 0, antes))
        self.assertEqual(r["tips"][0], "«leo» no ha cambiado la voz. No se ha usado: habla otra persona.")
        self.assertIn("habla otra persona", r["sources"][1]["note"])

    def test_cambiar_todos_los_audios_empieza_de_nuevo(self):
        """Lo que se contesto sobre los de antes ya no dice nada: con una sola voz no hay nada que preguntar."""
        self.assertEqual(self.corre(self.pide(("ana",)))["status"], "done")
        r = self.corre(self.pide(("leo",)))
        self.assertEqual((r["status"], list(r["by_source"])), ("done", ["leo"]))
        self.assertGreater(self.h.cuenta["pasos"], 0)
        self.assertIn("La que ya tenías se guarda", " ".join(e["message"] for e in self.h.eventos if e["event"] == "notice"))

    def test_borrar_la_voz_limpia_solo_obliga_a_limpiar_otra_vez(self):
        r = self.corre(self.pide(("ana",)))
        shutil.rmtree(os.path.join(self.d, "auto", "limpias"))
        r2 = self.corre(self.pide(("ana", "ana con musica")))
        self.assertEqual((r2["status"], sorted(r2["by_source"]), {s["state"] for s in r2["sources"]} & {"failed"}), ("done", ["ana", "ana con musica"], set()))
        self.assertEqual(r["status"], "done")

    def test_dice_que_audio_no_ha_hecho_falta(self):
        with mock.patch.multiple(autovoice, MIN_SECONDS=20.0, LOOK_SECONDS=10.0):
            r = self.corre(self.pide(("ana", "ana con musica"), minutes=0.5))
        self.assertEqual({s["id"]: s["state_text"] for s in r["sources"]}["ana con musica"], "No ha hecho falta")
        self.assertIn("«ana con musica» no ha hecho falta: con esta calidad basta con 30 s de voz.", r["tips"][0])

    def test_un_audio_que_no_se_encontraba_y_vuelve(self):
        falta = os.path.join(os.path.dirname(self.d), "vuelve.wav")
        r = self.pide(("ana",))
        r["sources"].append({"path": falta, "id": "vuelve"})
        fin = self.corre(r)
        self.assertEqual((fin["status"], fin["sources"][1]["state"]), ("done", "failed"))
        self.assertEqual(self.corre(r)["sources"][1]["note"], fin["sources"][1]["note"])
        shutil.copy(self.a["ana con musica"], falta)
        self.assertIn("vuelve", self.corre(r)["by_source"])

    def test_otro_entrenamiento_no_pisa_la_voz_de_antes(self):
        r = self.corre(self.pide())
        guardada = huella(r["output"])
        r2 = self.corre(self.pide(("ana con musica",)))
        self.assertTrue(r2["output"].endswith("Ana (2).surgevoice"))
        self.assertEqual(huella(r["output"]), guardada)

    def test_solo_escuchar_devuelve_el_plan_y_los_tiempos(self):
        r = self.corre(self.pide(stop_after="analyze"))
        self.assertEqual((r["status"], [q["label"] for q in r["qualities"]]), ("plan", ["Rápida", "Buena", "La mejor"]))
        t = [q["eta_seconds"] for q in r["qualities"]]
        self.assertEqual(t, sorted(t))
        self.assertEqual({s["id"]: s["plan"]["separate"] for s in r["sources"]}, {"ana": "no", "ana con musica": "where"})
        self.assertEqual(self.cuenta_bloques, Counter())


class PreguntasTest(Base):
    def test_quien_habla(self):
        r = self.corre(self.pide(("ana", "leo")))
        self.assertEqual((r["status"], r["what"]), ("need", "speaker"))
        q = next(e for e in self.h.eventos if e["event"] == "need")
        self.assertEqual([s["id"] for s in q["speakers"]], ["A", "B"])
        for s in q["speakers"]:
            self.assertEqual(len(s["samples"]), 3)
            for m in s["samples"]:
                self.assertAlmostEqual(wav_info(m["path"])["seconds"], m["seconds"], delta=0.1)
        ana = next(s["id"] for s in q["speakers"] if s["sources"] == ["ana"])
        self.assertEqual(self.corre(self.pide(("ana", "leo")))["status"], "need")  # sin contestar se vuelve a preguntar
        with self.assertRaises(UserError):
            self.corre(self.pide(("ana", "leo"), answer={"speaker": ["Z"]}))
        r = self.corre(self.pide(("ana", "leo"), answer={"speaker": [ana], "more_audio": "continue"}))
        self.assertEqual((r["status"], list(r["by_source"])), ("done", ["ana"]))
        self.assertIn("Es la voz de otra persona.", [x["why"] for x in r["left_out"]])
        # Y con las dos elegidas (si fueran la misma persona) se usan los dos audios.
        r = self.corre(self.pide(("ana", "leo"), minutes=3, answer={"speaker": "all"}))
        self.assertEqual(set(r["by_source"]), {"ana", "leo"})

    def test_si_parecia_una_voz_y_son_dos_se_pregunta(self):
        def todo_junto(ph):
            for p in ph:
                p["speaker"] = 0
            return False

        with mock.patch.object(pick, "group_speakers", todo_junto):  # al escuchar los primeros minutos parecia una sola
            self.assertEqual(self.corre(self.pide(("ana", "leo")))["status"], "done")
        self.assertEqual(self.corre(self.pide(("ana", "leo", "ana con musica")))["what"], "speaker")  # al oir mas se ve que son dos
        q = self.h.eventos[-1]
        self.assertEqual((q["unsure"], [s["chosen_before"] for s in q["speakers"]]), (False, [False, False]))
        self.assertIn("Se oyen 2 voces distintas.", q["message"])

    def test_si_no_esta_claro_cuantas_voces_hay_lo_dice(self):
        real = pick.group_speakers
        with mock.patch.object(pick, "group_speakers", lambda ph: real(ph) or True):
            self.assertEqual(self.corre(self.pide(("ana", "leo")))["what"], "speaker")
        q = self.h.eventos[-1]
        self.assertTrue(q["unsure"])
        self.assertIn("No está claro cuántas personas hablan", q["message"])
        self.assertIn("Si varias son la misma persona, elígelas todas.", q["message"])

    def test_poco_audio(self):
        r = self.corre(self.pide(("ana", "ana con musica"), answer=None))
        q = self.h.eventos[-1]
        self.assertEqual((r["status"], q["what"], q["can_continue"]), ("need", "more_audio", True))
        self.assertIn("Añade más audios o sigue de todas formas", q["message"])
        self.assertEqual(self.corre(self.pide(("ana", "ana con musica")))["status"], "done")

    def test_con_menos_de_un_minuto_no_se_puede(self):
        self.assertEqual(self.corre(self.pide(("corta",)))["status"], "need")  # aunque se conteste que siga
        q = self.h.eventos[-1]
        self.assertFalse(q["can_continue"])
        self.assertIn("al menos 1 minuto", q["message"])

    def test_el_modelo_que_separa(self):
        h = Herramientas()
        h.con_separador = h.separador_listo = False
        self.assertEqual(self.corre(self.pide(), h)["what"], "stems_model")
        h = Herramientas()
        h.con_separador = h.separador_listo = False
        r = self.corre(self.pide(answer={"stems_model": "skip", "more_audio": "continue"}), h)
        self.assertEqual((r["status"], h.cuenta["descarga"], h.sep.tramos), ("done", 0, 0))
        self.assertEqual(list(r["by_source"]), ["ana"])  # con musica debajo no se entrena
        self.assertEqual(r["left_out"][0]["why"], "Tiene música debajo y no se ha podido quitar.")
        self.assertIn("falta el modelo de separación", next(s["note"] for s in r["sources"] if s["id"] == "ana con musica"))
        h = Herramientas()
        h.con_separador = h.separador_listo = False
        r = self.corre(self.pide(answer={"stems_model": "accept", "more_audio": "continue"}), h)  # ahora si: se escucha otra vez
        self.assertEqual((r["status"], h.cuenta["descarga"], set(r["by_source"])), ("done", 1, {"ana", "ana con musica"}))
        self.assertGreater(h.sep.tramos, 0)


    def canciones(self, grupos):
        """Como si todos los audios fueran canciones y al compararlas salieran esos grupos (uno por frase, por turno)."""
        def reparte(ph):
            for i, p in enumerate(p for p in ph if p["label"] != pick.OUT):
                p["speaker"] = (p["src"] * 31 + p["block"] * 7 + p["i"]) % grupos
            return True

        for p in (mock.patch.object(pick, "group_speakers", reparte), mock.patch.object(autovoice.AutoVoice, "_songs", lambda s: True)):
            p.start()
            self.addCleanup(p.stop)

    def test_en_canciones_se_pregunta_una_vez_y_vienen_marcadas(self):
        self.canciones(3)
        r = self.corre(self.pide())
        q = self.h.eventos[-1]
        self.assertEqual((r["status"], q["what"], q["songs"]), ("need", "speaker", True))
        self.assertIn("deja marcados todos los de Ana", q["message"])
        self.assertTrue(self.vivo._clean_enough(False) or not self.vivo._order())  # ya se ha limpiado todo lo que hacia falta
        r = self.corre(self.pide(answer={"speaker": [s["id"] for s in q["speakers"]], "more_audio": "continue"}))
        self.assertEqual((r["status"], set(r["by_source"])), ("done", {"ana", "ana con musica"}))

    def test_la_pregunta_se_acaba_aunque_haya_muchos_grupos(self):
        """Los grupos que no caben en la lista tambien quedan apuntados. Antes parecian nuevos cada vez y se preguntaba sin fin."""
        self.canciones(16)
        with mock.patch.object(pick, "main_groups", lambda g, *a, **k: g):
            self.assertEqual(self.corre(self.pide())["what"], "speaker")
            q = self.h.eventos[-1]
            self.assertEqual(len(q["speakers"]), 12)
            ids = [s["id"] for s in q["speakers"]]
            r = self.corre(self.pide(answer={"speaker": ids, "more_audio": "continue"}))
            self.assertEqual(r["status"], "done")
            self.assertEqual(len(self.estado()["speaker"]["chosen"]), 16)  # no ha quitado ninguna: las que no se veian tampoco sobran

    def test_los_grupos_pequenos_no_se_tiran(self):
        """En unas canciones de una sola persona salian muchos grupos por debajo del 8 %: ni se ensenaban ni se usaban, y se iban en ellos tres
        cuartas partes de la voz, como si fueran de otra."""
        self.canciones(16)
        self.assertEqual(self.corre(self.pide())["what"], "speaker")
        q = self.h.eventos[-1]
        self.assertGreater(sum(s["share"] for s in q["speakers"]), 0.75)
        ids = [s["id"] for s in q["speakers"]]
        r = self.corre(self.pide(answer={"speaker": ids, "more_audio": "continue"}))
        self.assertEqual(r["status"], "done")
        self.assertFalse([w for w in self.estado()["selection"]["left_out"] if "otra persona" in w["why"]])
        # Si se quita uno, los que no se ensenaron van con el que mas se les parece: ni todos dentro ni todos fuera porque si.
        shutil.rmtree(self.d)
        self.corre(self.pide())
        r = self.corre(self.pide(answer={"speaker": ids[1:], "more_audio": "continue"}))
        self.assertEqual(r["status"], "done")
        fuera = sum(w["seconds"] for w in self.estado()["selection"]["left_out"] if "otra persona" in w["why"])
        self.assertGreater(fuera, 0)
        self.assertLess(fuera, 0.4 * self.estado()["selection"]["seconds"])

    def test_los_grupos_nuevos_se_dicen(self):
        """Al anadir canciones a una voz ya contestada, los grupos nuevos vienen senalados: la ventana los marca, y se quitan los que no sean."""
        self.canciones(3)
        self.corre(self.pide(("ana",)))
        ids = [s["id"] for s in self.h.eventos[-1]["speakers"]]
        self.assertFalse(any(s["new"] for s in self.h.eventos[-1]["speakers"]))  # la primera vez no hay de antes
        self.corre(self.pide(("ana",), answer={"speaker": ids[:1], "more_audio": "continue"}))
        antes = {":".join(r.split(":")[:3]) for v in self.estado()["speaker"]["refs"].values() for r in v}

        def reparte(ph):  # lo de antes, en sus grupos; lo nuevo, en otro
            for i, p in enumerate(p for p in ph if p["label"] != pick.OUT):
                p["speaker"] = (p["src"] * 31 + p["block"] * 7 + p["i"]) % 3 if p["ref"] in antes else 9
            return True

        with mock.patch.object(pick, "group_speakers", reparte), mock.patch.object(pick, "main_groups", lambda g, *a, **k: g):
            r = self.corre(self.pide(("ana", "ana con musica"), minutes=2, answer=None))
        q = self.h.eventos[-1]["speakers"]
        self.assertEqual((r["status"], r["what"]), ("need", "speaker"))
        self.assertEqual([(s["sources"], s["chosen_before"]) for s in q if s["new"]], [(["ana con musica"], False)])

    def test_se_puede_volver_a_elegir_la_voz(self):
        self.corre(self.pide(("ana", "leo"), answer=None))
        leo = next(s["id"] for s in self.h.eventos[-1]["speakers"] if s["sources"] == ["leo"])
        r = self.corre(self.pide(("ana", "leo"), answer={"speaker": [leo]}))
        q = self.h.eventos[-1]
        self.assertEqual((r["status"], q["what"]), ("need", "more_audio"))
        self.assertGreater(q["apart_seconds"], 30)  # lo que se ha dejado fuera por lo que contesto
        self.assertIn("Es la voz de otra persona", q["message"])
        r = self.corre(self.pide(("ana", "leo"), answer={"speaker": "again"}))
        self.assertEqual((r["status"], r["what"]), ("need", "speaker"))

    def test_hablar_con_musica_de_fondo_no_es_una_cancion(self):
        """Un podcast con una musica floja debajo se trataba como canciones: las voces de todos venian marcadas."""
        v = autovoice.AutoVoice(self.pide(), Herramientas())
        for db, es in ((None, True), (0.0, True), (-6.0, True), (-20.0, False), (-28.0, False)):
            v.s = {"sources": [{"state": "ready", "report": {"music": {"db": db, "share": 1.0}}}] * 2}
            self.assertEqual(v._songs(), es, db)
        v.s = {"sources": [{"state": "ready", "report": {"music": None}}]}
        self.assertFalse(v._songs())

    def test_en_canciones_avisa_si_se_ha_quedado_fuera_mas_de_lo_que_se_usa(self):
        """Marcar una sola de las varias en que sale una misma cantante deja fuera casi toda su voz: se dice, y se puede volver a elegir."""
        self.canciones(3)
        with mock.patch.multiple(autovoice, ASK_SECONDS=20.0, MIN_SECONDS=10.0):
            self.corre(self.pide(answer=None))
            uno = self.h.eventos[-1]["speakers"][0]["id"]
            r = self.corre(self.pide(answer={"speaker": [uno]}))
            q = self.h.eventos[-1]
            self.assertEqual((r["status"], q["what"], q["can_continue"]), ("need", "more_audio", True))
            self.assertGreater(q["apart_seconds"], q["usable_seconds"])
            self.assertIn("vuelve a elegir", q["message"])
            self.assertEqual(self.corre(self.pide(answer={"more_audio": "continue"}))["status"], "done")

    def test_seguir_sin_quitar_la_musica_tiene_vuelta_atras(self):
        h = Herramientas()
        h.con_separador = h.separador_listo = False
        r = self.corre(self.pide(("ana con musica",), answer={"stems_model": "skip"}), h)
        self.assertEqual((r["status"], r["what"], h.eventos[-1]["no_stems"]), ("need", "more_audio", True))
        h = Herramientas()
        h.con_separador = h.separador_listo = False
        self.assertEqual(self.corre(self.pide(("ana con musica",), answer=None), h)["what"], "stems_model")  # se vuelve a ofrecer
        h = Herramientas()
        h.con_separador = h.separador_listo = False
        self.assertEqual(self.corre(self.pide(("ana con musica",), answer={"stems_model": "accept", "more_audio": "continue"}), h)["status"], "done")


class PermisoTest(Base):
    def test_sin_permiso_no_se_abre_ni_un_audio(self):
        doc = os.path.join(self.t.name, "permiso.pdf")
        with open(doc, "w") as f:
            f.write("firmado")
        bien = hashlib.sha256(b"firmado").hexdigest()
        escrito = dict(PERMISO, basis="written_permission")
        malos = [None, {}, "sí", dict(PERMISO, basis="otro"), dict(PERMISO, voice_owner=" "), dict(PERMISO, confirmed=False), dict(PERMISO, confirmed="true"),
                 dict(PERMISO, date=""), dict(PERMISO, date="ayer"), escrito, dict(escrito, document={"path": doc}), dict(escrito, document={"path": doc, "sha256": "0" * 64}),
                 dict(escrito, document={"path": doc + "x", "sha256": bien})]
        abiertos = []
        with mock.patch.object(WavReader, "__init__", lambda self, path: abiertos.append(path)):
            for c in malos:
                with self.subTest(c=c), self.assertRaises(UserError):
                    self.corre(self.pide(consent=c))
        self.assertEqual((abiertos, os.path.exists(self.d)), ([], False))
        c = autobase.check_consent(dict(escrito, document={"path": doc, "sha256": bien.upper()}))
        self.assertEqual(c["document"], {"path": doc, "sha256": bien})
        m = autobase.consent_for_model(c)
        # La biblioteca de voces de la app lee "document" como texto: con otra cosa diria que falta el permiso.
        self.assertEqual((m["document"], m["document_sha256"], m["own_voice"], m["authorized"]), ("permiso.pdf", bien, False, True))

    def test_cada_permiso_queda_apuntado(self):
        self.corre(self.pide(stop_after="analyze"))
        self.corre(self.pide(stop_after="analyze", consent=dict(PERMISO, date="2026-02-01")))
        self.corre(self.pide(stop_after="analyze", consent=dict(PERMISO, date="2026-02-01")))
        self.assertEqual([c["date"] for c in self.estado()["consents"]], ["2026-01-15", "2026-02-01"])


class FallosTest(Base):
    def test_si_ningun_audio_vale_lo_dice(self):
        with self.assertRaisesRegex(UserError, "No se puede usar ningún audio.*no es un archivo WAV"):
            self.corre(self.pide(("rota",)))
        with self.assertRaisesRegex(UserError, "Añade al menos uno"):
            self.corre(self.pide(()))

    def test_la_voz_no_se_guarda_encima_de_un_audio(self):
        r = self.pide()
        antes = huella(r["sources"][0]["path"])
        with self.assertRaisesRegex(UserError, "encima de uno de tus audios"):
            self.corre(dict(r, output=r["sources"][0]["path"]))
        self.assertEqual(huella(r["sources"][0]["path"]), antes)

    def test_disco_sin_sitio(self):
        with mock.patch.object(shutil, "disk_usage", return_value=types.SimpleNamespace(free=10 ** 8)), self.assertRaisesRegex(UserError, "hacen falta .* GB y quedan 0,1 GB"):
            self.corre(self.pide())

    def test_sin_memoria_lo_dice_y_no_culpa_al_audio(self):
        lleno = RuntimeError("[enforce fail] DefaultCPUAllocator: can't allocate memory")
        for metodo, e in (("time_training", lleno), ("separator", MemoryError()), ("train", lleno)):  # en el orden en que hacen falta
            with self.subTest(metodo=metodo), mock.patch.object(Herramientas, metodo, side_effect=e), self.assertRaisesRegex(UserError, "sin memoria"):
                self.corre(self.pide())
        self.assertEqual(self.corre(self.pide())["status"], "done")

    def test_disco_lleno_a_mitad_no_culpa_al_audio(self):
        escribe, n = WavWriter.write, [0]

        def llena(self, x):
            n[0] += 1
            if n[0] > 3:
                raise OSError(errno.ENOSPC, "No space left on device")
            return escribe(self, x)

        with mock.patch.object(WavWriter, "write", llena), self.assertRaisesRegex(UserError, "Se ha llenado el disco"):
            self.corre(self.pide())
        self.assertEqual(self.corre(self.pide())["status"], "done")

    def test_un_audio_que_desaparece_a_medias_deja_lo_que_dio(self):
        copia = os.path.join(os.path.dirname(self.d), "copia.wav")
        shutil.copy(self.a["ana con musica"], copia)
        r = self.pide(("ana",), minutes=1.6)
        r["sources"].append({"path": copia, "id": "copia"})
        hecho = []

        def aviso(ev):
            for s in ev.get("sources", ()):
                if s["id"] == "copia" and s["good_seconds"] > 0 and not hecho:
                    hecho.append(1)
                    open(self.pausa, "w").close()

        self.assertEqual(self.corre(r, Herramientas(aviso))["status"], "paused")
        os.remove(copia)
        fin = self.corre(r)
        self.assertEqual(fin["status"], "done")
        self.assertIn("copia", fin["by_source"])

    def test_un_video_muy_fuerte_no_se_recorta(self):
        """El audio de algunos videos pasa de 1,0 (llega en coma flotante): ni se corta ni se toma por saturado."""
        with WavReader(self.a["ana"]) as r:
            x = r.read(0, r.frames)[:, 0]
        x *= 1.35 / np.abs(x).max()
        fuerte = os.path.join(os.path.dirname(self.d), "fuerte.wav")
        write_wav_float(fuerte, x, SR)
        r = self.corre(self.pide(sources=[{"path": fuerte, "noise": "no", "echo": "no"}]))
        self.assertEqual(r["status"], "done")
        auto = autovoice.AutoVoice(self.pide(sources=[fuerte]), self.h)
        auto.s = self.estado()
        bajadas = [p for p in auto._phrases() if p.get("gain")]
        self.assertTrue(bajadas)
        for p in bajadas:
            y, _ = auto._load(p)
            ini = round(p["start"] * SR)
            self.assertGreater(np.abs(y).max(), 1.0)
            self.assertGreater(sa.si_sdr(y, x[ini : ini + len(y)]), 40)
        for f in r["clean_files"]:
            with WavReader(f) as w:
                self.assertLessEqual(np.abs(w.read(0, w.frames)).max(), 10 ** (-1 / 20) + 1e-4)

    def test_dos_a_la_vez_en_la_misma_carpeta(self):
        os.makedirs(os.path.join(self.d, "auto"))
        with autobase.only_one(os.path.join(self.d, "auto", "en_uso.lock")), self.assertRaisesRegex(UserError, "otra ventana"):
            self.corre(self.pide())
        self.assertEqual(self.corre(self.pide(stop_after="analyze"))["status"], "plan")

    def test_un_audio_dentro_de_las_carpetas_de_trabajo(self):
        with self.assertRaisesRegex(UserError, "carpetas de trabajo"):
            self.corre(self.pide(sources=[{"path": os.path.join(self.d, "dataset", "x.wav")}]))

    def test_estado_estropeado(self):
        self.corre(self.pide(stop_after="analyze"))
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            f.write('{"format": 1, "sources": [{"pa')
        self.assertEqual(self.corre(self.pide())["status"], "done")

    def test_una_voz_hecha_con_la_version_anterior(self):
        """A su auto.json le falta lo que ahora se apunta de la voz terminada: vale igual, sin limpiar ni entrenar otra vez."""
        antes, s = self.corre(self.pide()), self.estado()
        s["selection"] = {k: v for k, v in s["selection"].items() if k not in ("by", "from")}
        del s["trained"]
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(s, f)
        r = self.corre(self.pide())
        self.assertEqual([r[k] for k in ("status", "by_source", "output")], [antes[k] for k in ("status", "by_source", "output")])
        self.assertEqual((self.h.cuenta["pasos"], self.cuenta_bloques), (0, Counter()))


    def _con_la_limpieza_de_antes(self, **cambia):
        s = self.estado()
        del s["clean"]
        s.update(cambia)
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(s, f)

    def test_lo_limpiado_con_la_version_anterior_se_rehace(self):
        """Una voz a medias que aun no se esta entrenando: se vuelve a limpiar con las cuentas de ahora."""
        with mock.patch.object(autovoice, "CLEAN_VERSION", 1):
            self.corre(self.pide(answer=None))  # se para a preguntar por el poco audio, con todo limpio
        bloques = sum(self.cuenta_bloques.values())
        self._con_la_limpieza_de_antes()
        self.assertEqual(self.corre(self.pide())["status"], "done")
        self.assertEqual(sum(self.cuenta_bloques.values()), bloques)

    def test_si_el_estado_no_se_deja_leer_no_se_tira_lo_entrenado(self):
        """Otro programa tiene cogido auto.json al darle a seguir: antes se empezaba desde cero, sin decir nada."""
        self.h = None
        r = self.corre(self.pide(answer=None))
        self.assertEqual(r["status"], "need")
        antes, abre = self.estado(), open

        def cogido(f, *a, **k):
            if str(f).endswith("auto.json"):
                raise PermissionError(13, "Permission denied")
            return abre(f, *a, **k)

        with mock.patch("builtins.open", cogido), mock.patch.object(autobase.time, "sleep"), mock.patch.object(autobase.time, "monotonic", side_effect=iter(range(0, 10**6, 2)).__next__):
            with self.assertRaisesRegex(UserError, "No se puede leer «auto.json».*lo hecho no se pierde"):
                autobase.read_json(os.path.join(self.d, "auto.json"))
        self.assertEqual(self.estado(), antes)
        self.assertIsNone(autobase.read_json(os.path.join(self.d, "no esta.json")))

    def test_un_bloque_que_no_se_deja_guardar_no_tira_la_cancion(self):
        """El antivirus tiene cogido un archivo de trabajo: se insiste y, si no hay forma, se para. No se entrena sin esa cancion."""
        guarda, fallos = autovoice.AutoVoice._write_block, []

        def cogido(auto, s, b, *a):
            if s["id"] == "ana con musica" and len(fallos) < cuantos:
                fallos.append(b)
                raise PermissionError("Otro programa tiene abierto «002_b0000.wav» y no deja guardarlo.")
            return guarda(auto, s, b, *a)

        for cuantos in (1, 99):
            fallos.clear()
            shutil.rmtree(self.d, ignore_errors=True)
            with mock.patch.object(autovoice.AutoVoice, "_write_block", cogido), mock.patch.object(autovoice.time, "sleep"):
                if cuantos == 1:
                    self.assertEqual(set(self.corre(self.pide())["by_source"]), {"ana", "ana con musica"})
                else:
                    with self.assertRaisesRegex(autobase.EngineError, "no deja guardarlo. Lo hecho no se pierde"):
                        self.corre(self.pide())
        self.assertNotEqual({s["id"]: s["state"] for s in self.estado()["sources"]}["ana con musica"], "failed")

    def test_la_tarjeta_falla_entrenando(self):
        e = RuntimeError("CUDA error: unspecified launch failure\nCUDA kernel errors might be asynchronously reported")
        with mock.patch.object(Herramientas, "train", side_effect=e), self.assertRaisesRegex(UserError, "ha dejado de responder. Reinicia"):
            self.corre(self.pide())

    def test_al_mejorarla_se_rehace_lo_limpiado_con_otra_version(self):
        """Con un audio mas se entrena desde cero: lo que se puntuo con una version anterior se vuelve a limpiar. Si solo se piden mas vueltas, no."""
        self.corre(self.pide(("ana",)))
        d = self.estado()
        for s in d["sources"]:
            s.update(clean=autovoice.STILL_GOOD - 1, key="de antes")
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(d, f)
        frases = os.path.join(self.d, "auto", "frases")
        for n in os.listdir(frases):  # los bloques que dejo aquella version llevan otra clave
            with open(os.path.join(frases, n), "r+") as f:
                b = json.load(f)
                f.seek(0)
                f.truncate()
                json.dump(dict(b, key="de antes"), f)
        self.corre(self.pide(("ana",), epochs=3))
        self.assertEqual(sum(self.cuenta_bloques.values()), 0)
        self.assertEqual(self.corre(self.pide(epochs=3))["status"], "done")
        self.assertEqual({k[0] for k in self.cuenta_bloques}, {"ana", "ana con musica"})
        self.assertEqual({s["clean"] for s in self.estado()["sources"]}, {autovoice.CLEAN_VERSION})

    @mock.patch.object(autovoice, "SPARE_QUICK", autovoice.SPARE)  # sin limpiar de mas por tener una tarjeta: aqui se cuentan los bloques
    def test_con_el_separador_nuevo_se_limpia_otra_vez(self):
        """Lo que se limpio con el ligero no se mezcla con lo del bueno: a medio limpiar se rehace; una voz terminada, al mejorarla; una que se
        esta entrenando se acaba como empezo."""
        bueno, con = self.bueno, lambda: {a["id"]: a["with"] for a in self.estado()["sources"]}
        self.corre(self.pide(answer=None))  # se para a preguntar, con todo limpio
        self.assertEqual(self.corre(self.pide(), bueno())["status"], "done")
        self.assertTrue(any("se limpia otra vez" in e.get("message", "") for e in self.h.eventos if e["event"] == "notice"))
        self.assertEqual(self.h.cuenta["cronometro"], 1)  # tarda otra cosa: si no, anunciaria el tiempo del ligero
        # La que no lleva musica no pasa por el separador: su limpieza vale igual y se aprovecha.
        self.assertEqual(({k[0] for k in self.cuenta_bloques}, con()["ana con musica"]), ({"ana con musica"}, "roformer"))
        self.corre(self.pide(), bueno())
        self.assertEqual(sum(self.cuenta_bloques.values()), 0)  # ya estaba con el bueno
        shutil.rmtree(self.d)
        self.corre(self.pide())
        self.assertEqual(con()["ana con musica"], "htdemucs")
        self.assertEqual(self.corre(self.pide(), bueno())["status"], "done")
        self.assertEqual({k[0] for k in self.cuenta_bloques}, {"ana con musica"})
        self.assertGreater(self.h.cuenta["pasos"], 0)
        self.corre(self.pide())  # y si luego se elige el ligero, lo bueno no se cambia por lo peor
        self.assertEqual((sum(self.cuenta_bloques.values()), con()["ana con musica"]), (0, "roformer"))

    def test_un_entrenamiento_empezado_no_se_tira(self):
        self.corre(self.pide())
        self._con_la_limpieza_de_antes(trained=None, export=None)  # entrenando ya, sin haber acabado
        self.assertEqual(self.corre(self.pide())["status"], "done")
        self.assertEqual(self.cuenta_bloques, Counter())

    def test_si_falla_la_tarjeta_no_se_culpa_al_audio(self):
        h = Herramientas()

        def rota(*a, **k):
            raise RuntimeError("cuDNN error: CUDNN_STATUS_INTERNAL_ERROR")

        h.sep = types.SimpleNamespace(separate=rota, tramos=0)
        with self.assertRaises(UserError) as c:
            self.corre(self.pide(), h)
        self.assertIn("La tarjeta gráfica ha dejado de responder", str(c.exception))

        self.assertFalse(autobase.card_failed(FileNotFoundError(2, "No existe", "Que me sacuda.wav")))
        self.assertFalse(autobase.card_failed(torch.OutOfMemoryError("CUDA out of memory.")))

    def test_a_la_tarjeta_le_falta_memoria(self):
        with mock.patch.object(Herramientas, "train", side_effect=MemoryError("Sin memoria en la GPU incluso dividiendo el lote en 4 trozos.")), self.assertRaises(UserError) as c:
            self.corre(self.pide())
        self.assertIn("A la tarjeta gráfica le falta memoria", str(c.exception))


class DeAntesTest(Base):
    """Carpetas empezadas con la 1.14 que se siguen con la limpieza nueva, y «Empezar otra vez»."""
    DOS = ("ana con musica", "ana")

    def setUp(self):
        super().setUp()
        p = mock.patch.object(autovoice, "MIN_SECONDS", 20.0)
        p.start()
        self.addCleanup(p.stop)

    def corta(self, **kw):
        return self.pide(self.DOS, minutes=0.6, epochs=4, **kw)

    def limpios(self):
        return {a["id"]: (a["clean"], a["with"]) for a in self.estado()["sources"]}

    def test_empezar_otra_vez_aguanta_una_pausa(self):
        """Se pide una sola vez. Antes, si se pausaba limpiando o salia una pregunta, al seguir volvia la voz descartada."""
        self.a_medias(("ana con musica",))
        self.vieja()

        def aviso(ev):
            if ev["event"] == "auto" and ev["phase"] == "clean" and ev["phase_value"] >= 0.4:
                open(self.pausa, "w").close()

        r = self.corre(self.corta(restart=True), self.bueno(aviso))
        self.assertEqual((r["status"], r["phase"], self.estado()["restart"]), ("paused", "clean", True))
        antes = self.cuenta_bloques
        r = self.corre(self.corta(), self.bueno())
        self.assertEqual((r["status"], sorted(r["by_source"])), ("done", ["ana", "ana con musica"]))
        self.assertEqual({k[0] for k in antes + self.cuenta_bloques}, set(self.DOS), "lo de antes se tenia que limpiar otra vez, y lo nuevo entrar")
        self.assertEqual(self.limpios(), dict.fromkeys(self.DOS, (autovoice.CLEAN_VERSION, "roformer")))
        self.assertFalse(self.estado()["restart"])
        self.assertTrue(any("empieza otra vez" in e.get("message", "") for e in self.h.eventos if e["event"] == "notice"))
        self.corre(self.corta(), self.bueno())
        self.assertEqual((sum(self.cuenta_bloques.values()), self.h.cuenta["pasos"]), (0, 0))

    def test_sin_nada_que_salvar_se_limpia_con_lo_nuevo(self):
        """Se corto en la primera vuelta, sin nada guardado: seguir con la limpieza de antes no salvaba nada."""
        h = Herramientas()
        h.train = mock.Mock(side_effect=RuntimeError("se ha ido la luz"))
        with self.assertRaises(RuntimeError):
            self.corre(self.corta(), h)
        self.assertIsNotNone(self.estado()["train"])
        self.vieja()
        self.assertEqual(self.corre(self.corta(), self.bueno())["status"], "done")
        # La que es solo voz no sale mejor con el separador nuevo: lo suyo vale.
        self.assertEqual(self.limpios(), {"ana con musica": (autovoice.CLEAN_VERSION, "roformer"), "ana": (2, "htdemucs")})

    def test_sin_con_que_separar_no_se_tira_lo_separado(self):
        """«Seguir sin quitar la musica» en una voz terminada: sus canciones ya estaban limpias."""
        self.corre(self.pide(("ana con musica",), minutes=0.6, epochs=4))
        self.vieja()
        h = self.bueno()
        h.con_separador = h.separador_listo = False
        r = self.corre(self.corta(answer={"stems_model": "skip", "more_audio": "continue"}), h)
        self.assertEqual((r["status"], sorted(r["by_source"]), {k[0] for k in self.cuenta_bloques}), ("done", ["ana", "ana con musica"], {"ana"}))
        # Cuando haya con que, se hace bien.
        self.corre(self.corta(), self.bueno())
        self.assertIn("ana con musica", {k[0] for k in self.cuenta_bloques})

    def test_si_no_puede_ni_empezar_se_sigue_con_lo_que_habia(self):
        """«Empezar otra vez» sin internet, sin sitio o con un audio que ya no esta: lo que estaba a medias sigue entero y se puede seguir."""
        dados = self.a_medias(("ana con musica",))
        self.vieja()
        h = self.bueno()
        h.separador_listo = False
        h.fetch = mock.Mock(side_effect=autobase.UserError("No se ha podido descargar."))
        with self.assertRaisesRegex(autobase.UserError, "No se ha podido descargar"):
            self.corre(self.pide(("ana con musica",), minutes=0.6, epochs=4, restart=True, answer={"stems_model": "accept", "more_audio": "continue"}), h)
        self.assertFalse(self.estado()["restart"])
        r = self.corre(self.pide(("ana con musica",), minutes=0.6, epochs=4))
        self.assertEqual((r["status"], sum(self.cuenta_bloques.values())), ("done", 0))
        self.assertEqual((dados + self.h.cuenta["pasos"]) % 4, 0)
        self.assertLess(self.h.cuenta["pasos"], 2 * dados)

    def test_el_si_al_separador_ligero_no_vale_para_el_bueno(self):
        """Dijo que si a bajar 80 MB: no se le bajan 1,8 GB ni se le limpia todo otra vez sin preguntarle."""
        self.corre(self.corta(answer={"stems_model": "accept"}))
        self.vieja()
        e = self.estado()
        e["train"] = e["trained"] = e["dataset"] = None
        e["accepted"].pop("stems_with", None)
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(e, f)
        h = self.bueno()
        h.con_separador = h.separador_listo = False
        r = self.corre(self.corta(), h)
        self.assertEqual((r["status"], r["what"], h.cuenta["descarga"], sum(self.cuenta_bloques.values())), ("need", "stems_model", 0, 0))
        h = self.bueno()
        h.con_separador = h.separador_listo = False
        r = self.corre(self.corta(answer={"stems_model": "accept", "more_audio": "continue"}), h)
        self.assertEqual((r["status"], h.cuenta["descarga"], self.limpios()["ana con musica"]), ("done", 1, (autovoice.CLEAN_VERSION, "roformer")))
        h = self.bueno()  # y ese si, ya apuntado con el suyo, no se vuelve a pedir
        h.con_separador = h.separador_listo = False
        self.assertNotEqual(self.corre(self.pide(self.DOS, minutes=0.7, epochs=4), h).get("what"), "stems_model")

    def test_una_cancion_que_ya_no_esta_conserva_lo_suyo(self):
        """Se limpio, se uso y el archivo se ha movido: al mejorar la voz no se puede limpiar otra vez, pero lo que habia sirve."""
        copia = os.path.join(self.t.name, "se va.wav")
        shutil.copy2(self.a["ana con musica"], copia)
        fuentes = [{"path": copia, "id": "se va"}, {"path": self.a["ana"], "id": "ana"}]
        antes = self.corre(self.pide(sources=fuentes, minutes=1.5, epochs=2))["by_source"]
        self.vieja()
        os.remove(copia)
        r = self.corre(self.pide(sources=fuentes, minutes=1.6, epochs=2), self.bueno())
        self.assertEqual((r["status"], r["by_source"]["se va"]), ("done", antes["se va"]))

    def test_pausar_una_mejora_no_la_da_por_hecha(self):
        """Voz terminada de la 1.14 que se mejora con la limpieza nueva. Pausada nada mas empezar, al seguir contestaba que ya estaba entrenada."""
        for fase, desde in (("measure", 0.0), ("analyze", 0.0), ("clean", 0.0), ("train", 0.3)):
            with self.subTest(fase=fase):
                shutil.rmtree(self.d, ignore_errors=True)
                voz = dict(output=os.path.join(self.t.name, "Ana.surgevoice"))
                self.corre(self.corta(**voz))
                self.vieja()

                def aviso(ev, fase=fase, desde=desde):
                    if ev["event"] == "auto" and ev["phase"] == fase and ev["phase_value"] >= desde:
                        open(self.pausa, "w").close()

                r = self.corre(self.corta(**voz), self.bueno(aviso))
                self.assertEqual((r["status"], r["phase"]), ("paused", fase))
                antes, dados = self.cuenta_bloques, self.h.cuenta["pasos"]
                r = self.corre(self.corta(**voz), self.bueno())
                self.assertEqual((r["status"], self.limpios()["ana con musica"]), ("done", (autovoice.CLEAN_VERSION, "roformer")))
                self.assertIn("ana con musica", {k[0] for k in antes + self.cuenta_bloques})
                self.assertGreaterEqual(dados + self.h.cuenta["pasos"], 4 * self.estado()["train"]["steps"])
                self.assertTrue(os.path.isfile(r["previous"] or ""), "la voz de antes se guarda")
                self.corre(self.corta(**voz), self.bueno())
                self.assertEqual((sum(self.cuenta_bloques.values()), self.h.cuenta["pasos"]), (0, 0))

    def test_lo_que_se_separo_antes_de_repasarlo_se_rehace_al_mejorarla(self):
        """Voz terminada con la limpieza de la 1.15 a la 1.17, que ya usaba las dos redes: al mejorarla se vuelve a sacar de las canciones, que ahora sale con
        bastantes menos agujeros. Lo que no paso por las redes vale igual, y una a medias se acaba como estaba."""
        antes = mock.patch.object(autovoice, "CLEAN_VERSION", 3)
        with antes:
            self.corre(self.corta(), self.bueno())
        self.corre(self.corta())  # con el separador ligero no se cambia por algo peor
        self.assertEqual((sum(self.cuenta_bloques.values()), self.limpios()["ana con musica"]), (0, (3, "roformer")))
        r = self.corre(self.corta(), self.bueno())
        self.assertEqual((r["status"], {k[0] for k in self.cuenta_bloques}), ("done", {"ana con musica"}))
        self.assertEqual(self.limpios(), {"ana con musica": (autovoice.CLEAN_VERSION, "roformer"), "ana": (3, "roformer")})
        self.assertGreater(self.h.cuenta["pasos"], 0)
        self.corre(self.corta(), self.bueno())
        self.assertEqual((sum(self.cuenta_bloques.values()), self.h.cuenta["pasos"]), (0, 0))
        shutil.rmtree(self.d)
        with antes:
            self.a_medias(("ana con musica",), self.bueno)
        self.assertEqual(self.corre(self.pide(("ana con musica",), minutes=0.6, epochs=4), self.bueno())["status"], "done")
        self.assertEqual(sum(self.cuenta_bloques.values()), 0)

    def test_quitar_un_audio_de_la_lista_a_medias(self):
        """Lo que ya se esta entrenando lleva sus frases: se acaba, y no se pierde el resultado por no encontrarlo en la lista."""
        self.a_medias(self.DOS)
        r = self.corre(self.pide(("ana",), minutes=0.6, epochs=4))
        self.assertEqual((r["status"], set(r["by_source"]) - {"ana"}), ("done", set()))
        self.assertGreater(r["voice_seconds"], 20)

    def test_se_puede_volver_a_la_que_estaba_a_medias(self):
        """Se pide empezar otra vez, se pausa al ver lo que tarda y se cambia de idea: lo de antes sigue entero y se acaba donde iba."""
        dados = self.a_medias(("ana con musica",))
        self.vieja()

        def aviso(ev):
            if ev["event"] == "auto" and ev["phase"] == "analyze":
                open(self.pausa, "w").close()

        una = lambda **kw: self.pide(("ana con musica",), minutes=0.6, epochs=4, **kw)
        self.assertEqual(self.corre(una(restart=True), self.bueno(aviso))["status"], "paused")
        self.assertTrue(self.estado()["restart"])
        r = self.corre(una(restart=False), self.bueno())
        self.assertEqual((r["status"], self.estado()["restart"], sum(self.cuenta_bloques.values())), ("done", False, 0))
        self.assertEqual((dados + self.h.cuenta["pasos"]) % 4, 0)
        self.assertLess(self.h.cuenta["pasos"], 2 * dados)

    def test_aprender_como_canta_sin_entrenar_otra_vez(self):
        """Una voz terminada antes de que se mirara como canta: se mide en sus frases y se guarda con ella. Ni se limpia ni se entrena nada."""
        voz = dict(output=os.path.join(self.t.name, "Con manera.surgevoice"))
        self.corre(self.corta(**voz))
        self.vieja()
        e = self.estado()
        v = autovoice.AutoVoice(self.corta(**voz), Herramientas())
        v.s = e
        e["export"]["key"] = v._export_key(voz["output"], ())  # como la guardaba la 1.15
        del e["export"]["result"]["manner"]
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(e, f)
        # Ni siquiera hacen falta los audios originales, y lo demas se queda como estaba.
        r = self.corre(dict(self.corta(only="manner", **voz), sources=[]), self.bueno())
        self.assertEqual((r["status"], r["manner"], sum(self.cuenta_bloques.values()), self.h.cuenta["pasos"], self.h.cuenta["exportar"]), ("done", ["Afinación: natural."], 0, 0, 1))
        self.assertTrue(os.path.isfile(r["previous"] or ""), "la de antes se guarda")
        ahora = self.estado()
        self.assertEqual([(s["id"], s.get("clean"), s.get("with"), s["state"]) for s in ahora["sources"]], [(s["id"], s.get("clean"), s.get("with"), s["state"]) for s in e["sources"]])
        self.assertEqual((ahora["trained"], r["tips"]), (e["trained"], []))
        # Lo demas sigue pendiente: si luego se quiere mejorar con la limpieza nueva, se hace entera.
        r = self.corre(self.corta(**voz), self.bueno())
        self.assertGreater(self.h.cuenta["pasos"], 0)
        # Si ya no estan los archivos con los que se entreno, la voz guardada vale como esta y no se empieza de cero.
        self.corre(self.corta(**voz), self.bueno())
        self.assertEqual((self.h.cuenta["pasos"], self.h.cuenta["exportar"]), (0, 0))
        e = self.estado()
        v.s = e
        e["export"]["key"] = v._export_key(voz["output"], ())
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(e, f)
        shutil.rmtree(os.path.join(self.d, "checkpoints"))
        r = self.corre(self.corta(**voz), self.bueno())
        self.assertEqual((r["status"], self.h.cuenta["pasos"], self.h.cuenta["exportar"]), ("done", 0, 0))
        with self.assertRaisesRegex(autovoice.UserError, "ya no están"):
            self.corre(self.corta(only="manner", **voz), self.bueno())

    def test_el_pulso_es_un_extra(self):
        """Saber si canta por delante o por detras del ritmo no puede parar un entrenamiento (un directo de tres horas sin memoria para el) ni dejar
        fuera una cancion (el antivirus tenia cogido el archivo)."""
        for falla in (mock.patch.object(autovoice.manner, "Hits", side_effect=MemoryError()), mock.patch.object(autovoice.np, "save", side_effect=PermissionError(13, "cogido"))):
            with self.subTest(falla=str(falla)):
                shutil.rmtree(self.d, ignore_errors=True)
                with falla:
                    r = self.corre(self.corta(), self.bueno())
                self.assertEqual((r["status"], "ana con musica" in r["by_source"], {s["state"] for s in r["sources"]} & {"failed"}), ("done", True, set()))

    def test_si_no_se_pudo_mirar_como_canta_se_puede_repetir(self):
        """Sin memoria al medir: la voz se guarda y vale, y antes se quedaba sin su manera para siempre, sin que nada lo dijera."""
        voz = dict(output=os.path.join(self.t.name, "Repetir.surgevoice"))
        h = self.bueno()
        bien = h.export
        h.export = lambda req, on: {k: v for k, v in bien(req, on).items() if k != "manner"}
        r = self.corre(self.corta(**voz), h)
        self.assertEqual((r["status"], "manner" in r), ("done", False))
        # Se pide sola y vuelve a fallar: la voz ni se toca, no quedan copias de mas y se dice lo que ha pasado de verdad (en las voces de la 1.14 salia «'restart'»).
        e = self.estado()
        for k in ("restart", "consents"):
            e.pop(k, None)
        with open(os.path.join(self.d, "auto.json"), "w") as f:
            json.dump(e, f)
        antes, h = huella(voz["output"]), self.bueno()
        h.export = mock.Mock(side_effect=OSError(28, "No space left on device"))
        with self.assertRaisesRegex(OSError, "No space left"):
            self.corre(self.corta(only="manner", **voz), h)
        self.assertEqual((huella(voz["output"]), h.export.call_args[0][0]["must"], os.listdir(os.path.join(self.d, "anteriores"))), (antes, "manner", []))
        # Y cuando se puede, se hace una vez y queda hecho.
        for veces in (1, 0):
            r = self.corre(self.corta(only="manner", **voz), self.bueno())
            self.assertEqual((r["status"], r["manner"], self.h.cuenta["exportar"], self.h.cuenta["pasos"]), ("done", ["Afinación: natural."], veces, 0))
        with mock.patch.object(autovoice.shutil, "disk_usage", return_value=types.SimpleNamespace(free=1e6)), self.assertRaisesRegex(autobase.UserError, "No hay sitio en el disco"):
            self.corre(self.corta(only="manner", **voz), self.bueno())

    def test_seguir_una_a_medias_no_reserva_sitio_para_descargar(self):
        self.a_medias(("ana con musica",))
        h = self.bueno()
        h.download_bytes = lambda stems=True: 1e18 if stems else 0
        self.assertEqual(self.corre(self.pide(("ana con musica",), minutes=0.6, epochs=4), h)["status"], "done")
        shutil.rmtree(self.d)
        with self.assertRaisesRegex(autobase.UserError, "No hay sitio en el disco"):
            self.corre(self.corta(), h)

    def test_de_la_tarjeta_al_procesador(self):
        """Iba para 200 vueltas y sigue con el procesador, que no da para tantas: acaba con lo que hay, lo dice y mas tarde se puede terminar."""
        def con(paso, firma, aviso=None):
            h = Herramientas(aviso)
            h.signature = lambda: firma
            h.time_training = lambda b, sr: {"step": paso, "train_load": 0.01, "epoch_extra": 0.001, "epoch_piece": 0.0001}
            return h

        def aviso(ev):
            if ev["event"] == "auto" and ev["phase"] == "train" and (ev.get("train") or {}).get("epoch", 0) >= 100:
                open(self.pausa, "w").close()

        pide = lambda: self.pide(("ana",), quality="good", minutes=0.4, epochs=None)
        self.assertEqual(self.corre(pide(), con(0.1, "tarjeta", aviso))["status"], "paused")
        r = self.corre(pide(), con(3.0, "procesador"))
        self.assertEqual((r["status"], self.h.cuenta["pasos"]), ("done", 0))
        self.assertRegex(r["tips"][0], r"Con el procesador se queda en la vuelta \d+ de 200")
        r = self.corre(pide(), con(0.1, "tarjeta"))
        self.assertEqual((r["status"], self.estado()["train"]["last"]["epoch"]), ("done", 200))
        self.assertFalse(any("procesador" in t for t in r["tips"]))

    def test_una_voz_sola_con_reverb_pasa_por_la_red_que_la_quita(self):
        """Sin musica no hacia falta separar, y con ello se saltaba tambien la red que quita la reverb y los dobles."""
        secas = []

        def separator(progress=None):
            return types.SimpleNamespace(separate=h.sep.separate, dry=lambda x, sr: secas.append(x.shape) or x)

        fuente = [{"path": self.a["ana"], "id": "ana", "echo": "yes"}]
        for nombre, usada in (("roformer", True), ("htdemucs", False)):
            with self.subTest(nombre):
                shutil.rmtree(self.d, ignore_errors=True)
                secas.clear()
                h = Herramientas()
                h.nombre_separador, h.separator = nombre, separator if usada else h.separator
                self.assertEqual(self.corre(self.pide(sources=fuente, minutes=0.6), h)["status"], "done")
                self.assertEqual(bool(secas), usada)

    def test_si_separar_es_rapido_se_limpia_mas_para_elegir(self):
        """Lo que se queda es lo que mejor ha salido, asi que cuanto mas haya de donde elegir, mejor. Con el procesador no: son horas."""
        v = autovoice.AutoVoice(self.pide(), self.bueno())
        for cual, tarda, sobra in (("roformer", 0.4, autovoice.SPARE_QUICK), ("roformer", 25.0, autovoice.SPARE), ("roformer", 0.0, autovoice.SPARE), ("htdemucs", 0.4, autovoice.SPARE)):
            v.s = {"separator": cual, "speed": {"segment": tarda}}
            self.assertEqual(v.spare(), sobra)
        bloques = {}
        for tarda in (0.02, 25.0):
            shutil.rmtree(self.d, ignore_errors=True)
            h = self.bueno()
            h.time_separation = lambda tarda=tarda: tarda
            self.assertEqual(self.corre(self.pide(("ana con musica", "ana", "corta"), minutes=0.6), h)["status"], "done")
            bloques[tarda] = sum(self.cuenta_bloques.values())
        self.assertGreater(bloques[0.02], bloques[25.0])

    def test_cada_frase_lleva_lo_que_se_ha_estropeado(self):
        """Con las redes buenas, la nota de una frase sale de cuanto la tapaba lo que se le ha quitado (mend.hurt). Se guarda con ella."""
        h = self.bueno()
        h.separator = lambda progress=None: types.SimpleNamespace(separate=h.sep.separate, dry=lambda x, sr: x)
        self.assertEqual(self.corre(self.pide(("ana con musica",), minutes=0.6), h)["status"], "done")
        d = [autobase.read_json(os.path.join(self.d, "auto", "frases", f)) for f in os.listdir(os.path.join(self.d, "auto", "frases"))]
        self.assertTrue(d and all("hurt" not in b["info"] for b in d))
        self.assertTrue(all(1.0 < p["hurt"] < 15.0 for b in d for p in b["phrases"] if p["label"] != pick.OUT))

    def test_el_eco_que_ya_no_esta_no_resta_nota(self):
        v = autovoice.AutoVoice(self.pide(("ana",)), self.bueno())
        v.s, v.stop = {"separator": "roformer"}, types.SimpleNamespace(check=lambda: None, paused=lambda: False)
        a = {"n": 1, "path": self.a["ana"], "title": "ana", "blocks": [[0.0, 20.0]], "sep": [False], "plan": {"noise": "no", "echo": True}, "with": "roformer",
             "report": {"level_db": -20.0, "use_channels": "mean", "echo_db": -5.0, "snr_db": 40.0, "music": None}}
        nota = {}
        for seca in (True, False):
            info = {"separated": seca, "dry": seca, "echo_db": None, "snr_before": None}
            with mock.patch.object(v, "_levels", lambda s: (np.full(400, 0.01), np.zeros(400, bool))), mock.patch.object(clean, "clean_block", lambda x, sr, *r, **k: (x.mean(axis=0), info, None)), \
                    mock.patch.object(v, "_keep_block", lambda s, b, sr, y, out, i, seca=seca: nota.update({seca: out})):
                v._clean_block(a, 0, lambda x: None)
        self.assertEqual({p["echo_db"] for p in nota[True]}, {None})
        self.assertEqual({p["echo_db"] for p in nota[False]}, {-5.0})
        self.assertGreater(sum(p["score"] for p in nota[True]), sum(p["score"] for p in nota[False]))


class VozSolaTest(Base):
    """«Mis audios ya son la voz sola, sin instrumental»: ni se separa ni se baja nada, y si aun asi suena musica no se entrena con ella dentro."""

    def sola(self, *fuentes, **kw):
        return [dict({"path": self.a.get(f, f), "id": os.path.basename(f), "music": "no", "noise": "auto", "echo": "auto", "alone": True}, **kw) for f in fuentes]

    @staticmethod
    def sin_separador(al_emitir=None, nombre="htdemucs"):
        h = Herramientas(al_emitir)
        h.con_separador = h.separador_listo = False
        h.nombre_separador = nombre
        return h

    def audios(self):
        return {s["id"]: s for s in self.estado()["sources"]}

    def avisos(self):
        return " ".join(e.get("message", "") for e in self.h.eventos if e["event"] == "notice")

    def guarda(self, nombre, x):
        path = os.path.join(os.path.dirname(self.d), nombre + ".wav")
        with WavWriter(path, SR, 1 if x.ndim == 1 else 2) as w:
            w.write(x.T)
        return path

    def lee(self, nombre):
        with WavReader(self.a[nombre]) as w:
            return w.read(0, w.frames).T

    def test_no_se_pide_nada_y_la_voz_queda_tal_cual(self):
        for nombre in ("htdemucs", "roformer"):  # el bueno son 1,8 GB
            with self.subTest(nombre):
                shutil.rmtree(self.d, ignore_errors=True)
                h = self.sin_separador(nombre=nombre)
                h.download_bytes = lambda stems=True: 1e18 if stems else 0  # tampoco cuenta en el sitio que hace falta
                r = self.corre(self.pide(sources=self.sola("ana")), h)
                self.assertEqual((r["status"], h.cuenta["descarga"], h.cuenta["cronometro"], h.sep.tramos), ("done", 0, 0, 0))
                a = self.audios()["ana"]
                self.assertEqual((a["alone"], a["mixed"], a["plan"]["separate"], r["sources"][0]["warn"]), (True, False, "no", ""))
                x = self.lee("ana")[0]
                frases = [p for p in self.vivo._phrases() if p["label"] != pick.OUT]
                self.assertGreater(len(frases), 10)
                for p in frases:
                    y, _ = self.vivo._load(p)
                    i = round(p["start"] * SR)
                    self.assertLess(np.abs(y - x[i : i + len(y)]).max(), 2e-7)  # lo que redondea un WAV de 24 bits

    def test_si_suena_musica_se_trata_como_una_cancion(self):
        self.assertEqual(self.corre(self.pide())["status"], "done")
        antes = self.audios()["ana con musica"]["key"]
        shutil.rmtree(self.d)
        r = self.corre(self.pide(sources=self.sola("ana", "ana con musica")))
        self.assertEqual((r["status"], set(r["by_source"])), ("done", {"ana", "ana con musica"}))
        a = self.audios()
        self.assertEqual([(a[i]["alone"], a[i]["mixed"]) for i in ("ana", "ana con musica")], [(True, False), (False, True)])
        self.assertEqual(a["ana con musica"]["key"], antes, "se limpia igual que sin marcarla")
        self.assertEqual({s["id"]: s["warn"] for s in r["sources"]}, {"ana": "", "ana con musica": "Suena música debajo: se le quita"})
        self.assertIn("En «ana con musica», que está marcado como voz sola, suena música debajo: se le quita, como a una canción.", self.avisos())
        self.assertEqual(self.h.cuenta["cronometro"], 1)  # no se contaba con ello, y el tiempo que falta tiene que saberlo
        # Al seguir otro dia ni se vuelve a avisar ni se repite nada.
        self.assertEqual(self.corre(self.pide(sources=self.sola("ana", "ana con musica"), epochs=3))["status"], "done")
        self.assertEqual((self.avisos(), sum(self.cuenta_bloques.values()), self.h.cuenta["cronometro"]), ("", 0, 0))

    def test_si_no_se_puede_quitar_solo_entra_lo_que_no_la_lleva(self):
        r = self.corre(self.pide(sources=self.sola("ana", "ana con musica")), self.sin_separador())
        self.assertEqual((r["status"], list(r["by_source"]), self.h.cuenta["descarga"]), ("done", ["ana"], 0))
        self.assertEqual(r["left_out"][0]["why"], "Tiene música debajo y no se ha podido quitar.")
        self.assertEqual({s["id"]: s["warn"] for s in r["sources"]}["ana con musica"], "Suena música debajo: no se puede usar")
        self.assertIn("solo se usan los trozos que no la llevan. Para aprovecharlo entero, elige «Quitar la música» en ese audio.", self.avisos())
        self.assertTrue(any("elige «Quitar la música» en ese audio" in t for t in r["tips"]), r["tips"])
        # Si con eso no llega, se ofrece quitarla. Hasta que se diga que si, no se baja nada.
        shutil.rmtree(self.d)
        for _ in range(2):
            r = self.corre(self.pide(sources=self.sola("ana con musica")), self.sin_separador())
            self.assertEqual((r["status"], r["what"], self.h.eventos[-1]["no_stems"], self.h.cuenta["descarga"]), ("need", "more_audio", True, 0))
        r = self.corre(self.pide(sources=self.sola("ana con musica"), answer={"stems_model": "accept", "more_audio": "continue"}), self.sin_separador())
        self.assertEqual((r["status"], self.h.cuenta["descarga"], list(r["by_source"])), ("done", 1, ["ana con musica"]))
        self.assertGreater(self.h.sep.tramos, 0)

    def test_con_musica_solo_en_una_parte(self):
        """Empieza a capela y luego entra la base: se aprovecha lo de antes, con un margen."""
        v, m = self.lee("ana")[0], self.lee("ana con musica")
        x = np.concatenate([np.stack([v, v]), np.stack([v, v]), m], axis=1)
        r = self.corre(self.pide(sources=self.sola(self.guarda("entra tarde", x)), minutes=2), self.sin_separador())
        self.assertEqual(r["status"], "done")
        usadas = [p for p in self.vivo._phrases() if p["label"] != pick.OUT]
        self.assertGreater(sum(p["seconds"] for p in usadas), 50)
        self.assertLessEqual(max(p["end"] for p in usadas), 120.0)  # la musica entra en el segundo 140
        self.assertEqual(self.audios()["entra tarde.wav"]["report"]["music_at"], [[120.0, 210.0]])
        self.assertEqual(r["sources"][0]["warn"], "Suena música debajo: solo se usa lo que no la lleva")

    def test_canciones_y_voces_solas_juntas(self):
        """A una voz hecha con voces solas se le anaden canciones, y al reves."""
        with mock.patch.object(autovoice, "MIN_SECONDS", 20.0):
            cancion = [{"path": self.a["ana con musica"], "id": "ana con musica"}]
            for primero, luego in ((self.sola("ana"), cancion), (cancion, self.sola("ana"))):
                with self.subTest(primero=primero[0]["id"]):
                    shutil.rmtree(self.d, ignore_errors=True)
                    self.assertEqual(self.corre(self.pide(sources=primero, minutes=0.6))["status"], "done")
                    r = self.corre(self.pide(sources=primero + luego, minutes=0.6))
                    self.assertEqual((r["status"], set(r["by_source"]), {k[0] for k in self.cuenta_bloques}), ("done", {"ana", "ana con musica"}, {luego[0]["id"]}))
                    self.assertEqual({i: a["alone"] for i, a in self.audios().items()}, {"ana": True, "ana con musica": False})

    def test_marcarla_a_medias_no_tira_lo_entrenado(self):
        """Lo que ya se esta entrenando se acaba, y se dice. El cambio cuenta al mejorarla, y si las frases son las mismas no se entrena otra vez."""
        with mock.patch.object(autovoice, "MIN_SECONDS", 20.0):
            dados = self.a_medias()
            pide = lambda: self.pide(sources=self.sola("ana"), minutes=0.6, epochs=4)
            r = self.corre(pide())
            self.assertEqual((r["status"], (dados + self.h.cuenta["pasos"]) % 4, sum(self.cuenta_bloques.values())), ("done", 0, 0))
            self.assertLess(self.h.cuenta["pasos"], 2 * dados)
            self.assertIn("Lo que has cambiado en los audios entra después", self.avisos())
            self.assertEqual(r["sources"][0]["state"], "changed")
            self.assertIn("Lo que has cambiado en los audios no cuenta en esta voz", r["tips"][0])
            r = self.corre(pide())
            self.assertEqual((r["status"], self.audios()["ana"]["alone"], self.h.cuenta["pasos"]), ("done", True, 0))

    def test_marcarla_sin_querer_no_tira_lo_limpio(self):
        """Quitar la musica o la reverb pueden ser horas: marcar la casilla y quitarla no puede obligar a repetirlas."""
        self.corre(self.pide(answer=None))  # se para a preguntar, con todo limpio
        for marcada in (True, False, True):
            with self.subTest(marcada=marcada):
                r = self.corre(self.pide(answer=None, **({"sources": self.sola("ana", "ana con musica")} if marcada else {})))
                self.assertEqual((r["status"], r["what"], sum(self.cuenta_bloques.values())), ("need", "more_audio", 0))
                self.assertEqual((self.audios()["ana con musica"]["mixed"], self.audios()["ana"]["alone"]), (marcada, marcada))

    def test_la_reverb_se_sigue_quitando_con_lo_que_haya(self):
        """Nunca se pide bajar nada por eso. Con el separador bueno ya puesto lo hace el, y su tiempo cuenta; si se pone despues, tambien."""
        sala = self.guarda("sala", sa.sala(self.lee("ana")[0], SR, 0.7, 2.0))
        secas = []
        for listo in (False, True):
            with self.subTest(separador=listo):
                h = self.sin_separador(nombre="roformer")
                h.con_separador = h.separador_listo = listo
                h.separator = lambda progress=None, h=h, listo=listo: types.SimpleNamespace(separate=h.sep.separate, dry=lambda x, sr: secas.append(1) or x) if listo else None
                with mock.patch.object(clean, "reduce_echo", side_effect=clean.reduce_echo) as wpe:
                    r = self.corre(self.pide(sources=self.sola(sala), minutes=0.6), h)
                self.assertEqual((r["status"], h.cuenta["descarga"], h.cuenta["cronometro"], bool(secas)), ("done", 0, int(listo), listo))
                a = self.audios()["sala.wav"]
                self.assertEqual((a["alone"], a["plan"]["echo"], a["plan"]["separate"], a["with"]), (True, True, "no", "roformer" if listo else "htdemucs"))
                self.assertEqual(sum(len(c.args[0]) > 20 * SR for c in wpe.call_args_list) > 0, not listo)
                self.assertEqual(sum(self.cuenta_bloques.values()), len(a["blocks"]))

    def test_se_pregunta_como_con_las_canciones(self):
        """Las frases de una misma persona cantando salen en varios grupos: se ensenan marcados, para quitar los que sobren."""
        r = self.corre(self.pide(sources=self.sola("ana", "leo")))
        q = self.h.eventos[-1]
        self.assertEqual((r["status"], q["what"], q["songs"], len(q["speakers"])), ("need", "speaker", True, 2))
        self.assertIn("deja marcados todos los de Ana", q["message"])

    def test_no_se_tira_la_voz_con_dobles(self):
        """Con las cuentas de una entrevista, dos voces a la vez no valen. En una acapella son los dobles y los coros."""
        x = self.lee("ana")[0]
        otra = sa.voz(70, SR, tono=195 * 1.26, garganta=1.15, semilla=1)[0][: len(x)]
        con_coro = self.guarda("coros", 0.7 * x + 0.5 * otra)
        frases, bloques = {}, {}
        for vez, alone in enumerate((True, False, True, False)):  # de cero y, despues, cambiando la casilla sobre lo hecho
            if vez < 2:
                shutil.rmtree(self.d, ignore_errors=True)
            self.corre(self.pide(sources=self.sola(con_coro, **({} if alone else {"alone": False})), minutes=1))
            frases[vez] = [(p["start"], p["end"], p["label"], p["score"], p["why"]) for p in self.vivo._phrases()]
            bloques[vez] = sum(self.cuenta_bloques.values())
        fuera = [sum(b - a for a, b, label, _, _ in frases[v] if label == pick.OUT) for v in range(4)]
        self.assertGreater(fuera[1], 10)
        self.assertEqual(fuera[0], 0)
        self.assertEqual((frases[2], frases[3]), (frases[0], frases[1]), "da igual cuando se marque")
        self.assertGreater(bloques[2], 0)   # de las que se descartaron no se guardo el audio
        self.assertEqual(bloques[3], 0)


class QuienCantaTest(Base):
    """Lo que se contesta de cada voz se recuerda por el sitio de la cancion en el que suena, no por el numero de frase."""

    def setUp(self):
        super().setUp()
        self.v = autovoice.AutoVoice(self.pide(), Herramientas())
        for c in ("muestras", "frases"):
            os.makedirs(self.v.sub(c), exist_ok=True)
        self.v._load = lambda p: (np.full(SR, 0.1, np.float32), SR)
        self.v.s = {"sources": [self.cancion(1)], "speaker": None}

    @staticmethod
    def cancion(n):
        return {"n": n, "id": str(n), "title": "cancion %d" % n, "state": "ready", "report": {"music": {"db": 0.0}}, "blocks": [[0, 58]], "plan": {}, "done": {}}

    @staticmethod
    def frases(src, quien, cuantas, desde, dura=5.0, i0=0):
        r = np.random.RandomState(quien)
        Q = pick.Q
        return [{"src": src, "block": 0, "i": i0 + i, "ref": "%d:0:%d" % (src, i0 + i), "seconds": dura, "label": pick.GOOD, "score": 90, "why": "", "f0": 200.0, "level_db": -20.0, "start": desde + 6.0 * i,
                 "end": desde + 6.0 * i + dura, "speaker": quien, "strength": 0.9,
                 "stats": {"n": 300, "m": (np.full(Q, 0.4 * quien) + 0.05 * r.normal(size=Q)).tolist(), "c": (0.5 * np.eye(Q))[np.triu_indices(Q)].tolist(), "f": 40.0 + quien}} for i in range(cuantas)]

    def quien(self, ph, quita=()):
        """Los grupos que se dan por suyos. Si pregunta, deja marcados todos menos esos y dice cuales ha ensenado."""
        try:
            return self.v._who(ph, pick.speaker_groups(ph), False, False), None
        except autobase.Need as e:
            ids = [p["id"] for p in e.data["speakers"]]
            self.v._answer_speaker([i for i in ids if i not in quita])
            return self.v._who(ph, pick.speaker_groups(ph), False, False), ids

    def test_lo_que_se_quito_sigue_quitado(self):
        """Un invitado que pesa poco no sale en la segunda pregunta: volvia a entrar porque se le daba al grupo que mas se le parece."""
        ph = self.frases(1, 0, 44, 0) + self.frases(1, 1, 17, 300, i0=44) + self.frases(1, 2, 5, 420, i0=61) + self.frases(1, 3, 5, 460, i0=66)
        quedan, vistos = self.quien(ph, quita=("C", "D"))
        self.assertEqual((quedan, vistos), ({0, 1}, ["A", "B", "C"]))
        self.v.s["sources"].append(self.cancion(2))
        ph += self.frases(2, 4, 12, 0)
        quedan, vistos = self.quien(ph)
        self.assertNotIn("C", vistos)
        self.assertEqual(quedan, {0, 1, 4})

    def test_vale_aunque_se_limpie_otra_vez(self):
        """Al limpiar con lo nuevo salen otras frases: por numero, la respuesta de una pasaba a otra y colaba a quien se habia quitado."""
        ph = self.frases(1, 0, 40, 0) + self.frases(1, 1, 30, 300, i0=40)
        for de_antes in (False, True):  # tambien la contestada con la 1.14, que solo apuntaba el numero
            with self.subTest(de_la_1_14=de_antes):
                self.v.s["speaker"] = None
                quedan, _ = self.quien(ph, quita=("B",))
                self.assertEqual(quedan, {0})
                if de_antes:
                    sp = self.v.s["speaker"]
                    sp["refs"] = {c: [":".join(r.split(":")[:3]) for r in rs] for c, rs in sp["refs"].items()}
                    with open(self.v.sub("frases", "001_b0000.json"), "w") as f:
                        json.dump({"phrases": ph}, f)
                    self.v._place(sp["refs"])
                # ahora la otra persona va antes, y las frases se cortan de otra manera
                nuevas = self.frases(1, 1, 45, 300.5, dura=3.0) + self.frases(1, 0, 60, 0.5, dura=3.0, i0=45)
                nuevas = [p for p in nuevas if (p["speaker"] == 1) == (p["start"] >= 300) and p["start"] < 480]
                self.assertEqual(self.quien(nuevas), ({0}, None))

    def test_volver_a_elegir_las_ensena_todas(self):
        """«Volver a elegir la voz» no preguntaba nada si lo que quedo fuera pesaba poco."""
        ph = self.frases(1, 0, 40, 0) + self.frases(1, 1, 2, 300, i0=40)
        self.v._songs = lambda: False
        self.assertEqual(self.quien(ph), ({0}, None))
        self.v._answer_speaker("again")
        self.assertEqual(self.quien(ph), ({0, 1}, ["A", "B"]))


class PiezasTest(unittest.TestCase):
    def test_tiempo_en_palabras(self):
        casos = [(5, False, "Queda menos de 1 minuto."), (60, False, "Queda alrededor de 1 minuto."), (240, False, "Quedan unos 4 minutos."), (740, False, "Quedan unos 10 minutos."),
                 (240, True, "Quedan como mucho 4 minutos."), (3600, True, "Queda como mucho 1 hora."), (4300, True, "Queda como mucho 1 hora y 10 minutos."),
                 (7300, False, "Quedan unas 2 horas."), (16 * 3600, True, "Quedan como mucho 16 horas."), (62 * 3600, True, "Quedan como mucho 2 días y 14 horas.")]
        for s, m, t in casos:
            self.assertEqual(autobase.eta_text(s, m), t)
        self.assertEqual([autobase.minutes_text(s) for s in (8, 60, 95, 1500)], ["8 s", "1 min", "1 min 35 s", "25 min"])

    def test_reparto_por_todo_el_audio(self):
        for n in (0, 1, 2, 5, 8, 13):
            self.assertEqual(sorted(autovoice.spread(n)), list(range(n)))
        self.assertEqual(autovoice.spread(8)[:4], [0, 4, 2, 6])

    def test_json_atomico(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "a.json")
            autobase.write_json(p, {"a": 1})
            with self.assertRaises(TypeError):
                autobase.write_json(p, {"a": object()})
            self.assertEqual(autobase.read_json(p), {"a": 1})
            self.assertIsNone(autobase.read_json(p + "no"))

    def test_la_nota_no_cambia_sin_subir_la_version(self):
        """Los bloques guardados llevan la nota dentro: si se cambian los umbrales hay que subir CLEAN_VERSION."""
        self.assertEqual((autovoice.CLEAN_VERSION, pick.GOOD_AT, pick.REGULAR_AT, pick.HURT_FROM, pick.HURT_COST, pick.HURT_MOST), (4, 70, 45, 2.5, 10.0, 55.0))


if __name__ == "__main__":
    unittest.main()
