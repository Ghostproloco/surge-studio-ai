"""Pruebas de la capa que une la voz automatica con el trabajador (python -m unittest desde ai/worker).

Aqui el dataset, el entrenador, el indice y el .surgevoice son los de verdad, con un modelo diminuto; HuBERT, RMVPE y
HTDemucs se sustituyen por calculos sinteticos. Con SURGE_VOICE_BASE y SURGE_STEMS_MODEL se prueban tambien los reales."""
import errno
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

os.environ.setdefault("OPENBLAS_NUM_THREADS", "1")  # con mas hilos, las matrices pequenas van mucho mas lentas

import numpy as np  # noqa: E402
import torch
from torch import nn
from torch.nn import functional as F

HERE = os.path.dirname(os.path.abspath(__file__))
WORKER = os.path.dirname(HERE)
sys.path.insert(0, WORKER)
sys.path.insert(0, HERE)

import senales_auto as sa  # noqa: E402
import voice_worker  # noqa: E402
from surge_voice import autobase, autovoice, clean, commands_auto, dataset, roformer, surgevoice, train_model, trainer  # noqa: E402
from surge_voice.wavstream import WavReader, WavWriter, wav_info  # noqa: E402

SR = 24000
PERMISO = {"basis": "own", "voice_owner": "Ana", "confirmed": True, "date": "2026-01-15"}
TINY = {"sr": 40000, "n_fft": 512, "hop": 400, "win": 512, "n_mels": 40, "segment": 6400,
        "model": [257, 16, 16, 16, 32, 2, 2, 3, 0, "1", [3], [[1, 3, 5]], [10, 10, 2, 2], 32, [20, 20, 4, 4], 4, 16, 40000]}
BASE = os.environ.get("SURGE_VOICE_BASE", "")
STEMS = os.environ.get("SURGE_STEMS_MODEL", "")


def leido(path):
    with open(path, "rb") as f:
        return f.read()


class Discriminador(nn.Module):
    """Con la forma del de verdad, pero diminuto."""

    def __init__(self):
        super().__init__()
        self.net = nn.ModuleList([nn.Conv1d(1, 8, 15, 4, 7), nn.Conv1d(8, 1, 3, 1, 1)])

    def uno(self, x):
        maps = []
        for c in self.net:
            x = F.leaky_relu(c(x), 0.1)
            maps.append(x)
        return [torch.flatten(x, 1, -1)], [maps]

    def forward(self, y, g):
        (a, b), (c, d) = self.uno(y), self.uno(g)
        return a, c, b, d


class Hubert:
    def extract(self, wav, version):
        return torch.randn(1, (wav.shape[1] - 400) // 320 + 1, 768, generator=torch.Generator().manual_seed(1)) * 0.1


class Rmvpe:
    def f0(self, audio):
        return np.full(len(audio) // 160 + 1, 150.0)

    def salience(self, audio):  # [tramas, 360 pasos de 20 cents]: siempre la misma nota
        x = np.arange(360)
        return np.tile(np.exp(-0.5 * ((x - 135) / 1.5) ** 2), (len(audio) // 160 + 1, 1))


class CronometroTest(unittest.TestCase):
    def test_una_pasada_lenta_no_engana(self):
        """La primera puede pillar al ordenador ocupado (o incluir los preparativos de la GPU): vale la mejor de dos."""
        for dispositivo in ("cpu", "cuda"):
            t, veces = commands_auto.WorkerTools(voice_worker, {}), []
            t._device = dispositivo

            def pasada(veces=veces):
                veces.append(1)
                time.sleep(0.5 if len(veces) == 1 else 0.02)

            self.assertLess(t._timed(pasada), 0.4)
            self.assertEqual(len(veces), 2)


class TarjetaTest(unittest.TestCase):
    def test_el_lote_no_crece_con_la_tarjeta(self):
        """Las vueltas son las mismas: con un lote de 16 se darian la cuarta parte de los pasos."""
        for libre, lote in ((2000, 2), (5000, 4), (11000, 4), (24000, 4)):
            t = commands_auto.WorkerTools(voice_worker, {})
            t._device = "cuda"
            with mock.patch.object(voice_worker, "gpu_info", lambda libre=libre: {"recommended_batch": voice_worker.recommend_batch(libre)}):
                self.assertEqual(t.default_batch(), lote)

    def test_si_no_cabe_en_la_tarjeta_se_sigue_con_el_procesador(self):
        dicho, donde = [], []
        t = commands_auto.WorkerTools(voice_worker, {"precision": "fp16"})
        t._device = "cuda"

        def mide(batch, sr):
            donde.append(t.device)
            if t.device == "cuda":
                raise torch.OutOfMemoryError("CUDA out of memory. Tried to allocate 20.00 MiB")
            return {"step": 1.0}

        with mock.patch.object(t, "_time_training", mide), mock.patch.object(t, "emit", lambda **k: dicho.append(k)):
            self.assertEqual(t.time_training(4, "40k"), {"step": 1.0})
        self.assertEqual((donde, t.req["device"], t.req["precision"]), (["cuda", "cpu"], "cpu", "fp32"))  # la fp16 es solo de las tarjetas
        self.assertIn("no tiene memoria para entrenar", dicho[-1]["message"])


class SeparadorTest(unittest.TestCase):
    """Cual se usa: el bueno (dos redes) o el ligero (HTDemucs)."""

    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = t.name

    def tools(self, dispositivo="cpu", **req):
        t = commands_auto.WorkerTools(voice_worker, dict({"stems_dir": self.d}, **req))
        t._device = dispositivo
        return t

    def pon(self, *nombres):
        for n in nombres:
            with open(roformer.path_of(self.d, n), "wb") as f:
                f.write(b"x" * 10)
            with open(roformer.path_of(self.d, n) + ".json", "w") as f:
                json.dump({"sha256": roformer.MODELS[n]["sha256"], "size": 10}, f)

    def test_quien_decide(self):
        self.assertTrue(self.tools("cuda").best)  # con tarjeta, el bueno
        self.assertFalse(self.tools("cpu").best)  # con el procesador tarda: solo si se pide
        self.assertTrue(self.tools("cpu", separator="best").best)
        self.assertFalse(self.tools("cuda", separator="light").best)
        self.pon("voz", "seca")
        self.assertTrue(self.tools("cpu").best)  # ya bajado, se aprovecha
        self.assertEqual((self.tools("cpu").separator_name(), self.tools("cpu", separator="light").separator_name()), ("roformer", "htdemucs"))

    def test_hasta_que_no_estan_las_dos_no_esta(self):
        t = self.tools(separator="best")
        self.assertFalse(t.stems_ready())
        self.assertIsNone(t.separator())
        todo = t.stems_mb()
        self.assertIn("1,8 GB", t.stems_notice())
        self.pon("voz")
        self.assertFalse(self.tools(separator="best").stems_ready())
        self.assertLess(self.tools(separator="best").stems_mb(), 0.6 * todo)  # la que ya esta no se vuelve a bajar
        self.pon("seca")
        t = self.tools(separator="best")
        self.assertTrue(t.stems_ready() and t.can_separate() and clean.can_dry(t.separator()))
        self.assertFalse(clean.can_dry(commands_auto._Separator(t, None)))

    def test_bajar_solo_lo_que_falta_y_borrar_el_original(self):
        self.pon("voz")
        t, bajado, dicho = self.tools(separator="best"), [], []

        def fetch(url, dest, size, sha, told, what):
            bajado.append((url, size, sha))
            told(size // 2)
            with open(dest, "wb") as f:
                f.write(b"original")

        def prepare(orig, folder, name):
            self.assertTrue(os.path.isfile(orig))
            self.pon(name)

        with mock.patch("surge_voice.commands_sing.fetch", fetch), mock.patch.object(roformer, "prepare", prepare), mock.patch.object(t, "_pretrained_missing", lambda: []):
            t.fetch(lambda msg, v: dicho.append((msg, v)), True)
        m = roformer.MODELS["seca"]
        self.assertEqual(bajado, [(m["url"], m["size"], m["sha256"])])
        self.assertIn("MB)", dicho[0][0])
        self.assertTrue(all(0 <= v <= 0.31 for _, v in dicho))
        self.assertFalse(any(f.endswith(".descarga") for f in os.listdir(self.d)))
        self.assertTrue(self.tools(separator="best").stems_ready())

    def test_si_no_se_puede_guardar_no_se_baja_otra_vez(self):
        """Casi 1 GB por red: con el disco lleno o el antivirus en medio, se tiraba y se le echaba la culpa a internet."""
        def fetch(url, dest, size, sha, told, what):
            with open(dest, "wb") as f:
                f.write(b"original")

        for error, dice, queda in ((OSError(errno.ENOSPC, "lleno"), "No queda sitio", True), (PermissionError("cogido"), "otro programa", True), (ValueError("no encaja"), "no encaja", False)):
            with self.subTest(dice):
                t = self.tools(separator="best")
                with mock.patch("surge_voice.commands_sing.fetch", fetch), mock.patch.object(roformer, "prepare", mock.Mock(side_effect=error)), \
                        mock.patch.object(t, "_pretrained_missing", lambda: []), self.assertRaisesRegex(ValueError, dice):
                    t.fetch(lambda msg, v: None, True)
                self.assertEqual(any(f.endswith(".descarga") for f in os.listdir(self.d)), queda)

    def test_sin_memoria_no_se_borra_la_red(self):
        self.pon("voz", "seca")
        t = self.tools(separator="best")
        for error, sale, queda in ((MemoryError(), MemoryError, True), (RuntimeError("DefaultCPUAllocator: not enough memory: you tried to allocate 9 bytes."), RuntimeError, True),
                                   (PermissionError("cogido"), autobase.EngineError, True), (ValueError("roto"), autobase.EngineError, False)):
            with self.subTest(error=repr(error)), mock.patch.object(roformer, "load", mock.Mock(side_effect=error)), self.assertRaises(sale):
                t._load_net("voz")
            self.assertEqual(roformer.ready(self.d, "voz"), queda)

    def test_solo_se_reserva_disco_para_lo_que_se_va_a_bajar(self):
        t = self.tools(separator="best")
        with mock.patch.object(t, "_pretrained_missing", lambda: [5]):
            self.assertGreater(t.download_bytes(), 2.5e9)
            self.assertEqual(t.download_bytes(False), 5)

    def test_las_dos_pasadas_y_lo_que_se_deja(self):
        t, visto = self.tools(separator="best"), []
        self.pon("voz", "seca")
        redes = {"voz": lambda x: 0.8 * x, "seca": lambda x: 0.5 * x}
        with mock.patch.object(t, "_load_net", lambda n: n), \
                mock.patch.object(roformer, "separate", lambda net, x, sr, device, progress: (progress and progress(1.0), np.asarray(redes[net](x)))[1]):
            sep = t.separator(visto.append)
            x = np.ones((2, 100), np.float32)
            s = sep.separate(x, 44100)
            self.assertTrue(np.allclose(s["vocals"], 0.8) and np.allclose(s["other"], 0.2))
            self.assertTrue(np.allclose(sep.dry(s["vocals"], 44100), 0.4 + 0.1 * 0.4))  # la decima parte de lo que quita
            self.assertEqual(visto, [0.5, 1.0])


class CapaTest(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = t.name
        v = sa.voz(100, SR, tono=195, garganta=1.15, semilla=1)[0]
        _, puesto = sa.suma(v, sa.musica(100, SR), 12)
        self.audio = os.path.join(self.d, "ana.wav")
        with WavWriter(self.audio, SR, 2) as w:
            w.write(sa.con_musica(v, puesto).T)
        self.salida = []
        separa = sa.Separador()
        torch.set_num_threads(2)
        for p in (mock.patch.object(voice_worker, "emit", lambda **k: self.salida.append(k)), mock.patch.object(voice_worker, "_load_base", lambda *a, **k: (Hubert(), Rmvpe())),
                  mock.patch.object(voice_worker, "base_status", lambda b: {"ready": True}), mock.patch.object(train_model, "MultiPeriodDiscriminator", Discriminador),
                  mock.patch.object(trainer, "MultiPeriodDiscriminator", Discriminador), mock.patch.object(commands_auto.WorkerTools, "stems_ready", lambda s: True),
                  mock.patch.object(commands_auto.WorkerTools, "_load_stems", lambda s: None),
                  mock.patch.object(commands_auto.WorkerTools, "separate", lambda s, x, sr, progress=None: separa.separate(x, sr)),
                  mock.patch.object(commands_auto, "_start", lambda req: None), *(mock.patch.object(*x) for x in sa.PUROS)):
            p.start()
            self.addCleanup(p.stop)

    def pide(self, **kw):
        r = {"run_dir": os.path.join(self.d, "voz"), "base_dir": self.d, "stems_dir": self.d, "name": "Ana", "creator": "Prueba", "sources": [{"path": self.audio}],
             "quality": "fast", "minutes": 1.1, "epochs": 2, "batch_size": 4, "device": "cpu", "config": TINY, "consent": PERMISO, "answer": {"more_audio": "continue"},
             "pause_file": os.path.join(self.d, "pausa")}
        r.update(kw)
        self.salida.clear()
        voice_worker.COMMANDS["auto"](r)
        self.assertEqual(self.salida[-1]["event"], "result")
        self.assertEqual(sum(e["event"] == "result" for e in self.salida), 1, "un solo resultado, aunque dentro corran varias ordenes")
        self.assertLessEqual({e["event"] for e in self.salida}, {"auto", "need", "notice", "result"})
        return self.salida[-1]

    def test_hasta_un_surgevoice_que_se_puede_abrir(self):
        r = self.pide()
        self.assertEqual(r["status"], "done")
        pesos, man, indice = surgevoice.read_surgevoice(r["output"])
        self.assertEqual((man["name"], man["creator"], man["consent"]["voice_owner"], man["consent"]["basis"], man["consent"]["own_voice"]), ("Ana", "Prueba", "Ana", "own", True))
        self.assertEqual(man["training"]["epochs"], 2)
        self.assertTrue(pesos and indice)
        self.assertTrue(os.path.isfile(r["pth"]) and os.path.isfile(r["index"]))
        pasos = [e["train"] for e in self.salida if e["event"] == "auto" and "loss_mel" in e.get("train", {})]
        self.assertTrue(pasos and all({"epoch", "epochs", "step", "steps", "global_step", "sec_per_step"} <= set(p) for p in pasos if "step" in p))
        self.assertEqual(set(os.listdir(os.path.join(self.d, "voz", "checkpoints"))), set(autovoice.CHECKPOINTS))
        # De cada vuelta llega si ha mejorado y una muestra para oirla junto a la voz de verdad.
        fin = pasos[-1]
        self.assertEqual((wav_info(fin["preview"])["frames"], r["best_epoch"], r["stopped_early"]), (wav_info(fin["preview_real"])["frames"], fin["best_epoch"], False))
        self.assertGreater(fin["val_start"], 0)
        self.assertGreater(r["range"]["mid"], 100)
        self.assertGreater(self.lista()["report"]["silence_pieces"], 0)

    def lista(self):
        return dataset.read_filelist(os.path.join(self.d, "voz", "dataset"))

    def test_hasta_el_final_con_la_voz_sola_y_sin_separador(self):
        """Marcada como voz sola, sale la voz entrenada sin preguntar por el separador, sin bajarlo y sin cargarlo."""
        sola, nunca = os.path.join(self.d, "ana (acapella).wav"), mock.Mock(side_effect=AssertionError("no habia nada que separar"))
        v = sa.voz(100, SR, tono=195, garganta=1.15, semilla=1)[0]
        with WavWriter(sola, SR, 2) as w:
            w.write(np.stack([v, v], axis=1))
        with mock.patch.object(commands_auto.WorkerTools, "stems_ready", lambda s: False), mock.patch.object(commands_auto.WorkerTools, "_load_stems", nunca), \
                mock.patch.object(commands_auto.WorkerTools, "separate", nunca), mock.patch.object(commands_auto.WorkerTools, "time_separation", nunca):
            r = self.pide(sources=[{"path": sola, "music": "no", "noise": "auto", "echo": "auto", "alone": True}])
        self.assertEqual((r["status"], nunca.call_count), ("done", 0))
        self.assertFalse(any(e["event"] == "need" for e in self.salida))
        self.assertTrue(surgevoice.read_surgevoice(r["output"])[0] and os.path.isfile(r["pth"]))
        self.assertGreater(self.lista()["report"]["pieces"], 0)

    def test_para_solo_cuando_ya_no_mejora(self):
        with mock.patch.object(trainer, "validate_conversion", lambda *a: 1.0):  # ninguna vuelta mejora a la primera
            r = self.pide(epochs=6, patience=2, min_epochs=2)
        ultima = [e for e in self.salida if e["event"] == "auto" and e.get("train", {}).get("stopped")][-1]
        self.assertEqual((r["status"], r["stopped_early"], r["best_epoch"], ultima["train"]["epoch"]), ("done", True, 1, 3))
        self.assertIn("ya no mejora", ultima["message"])
        self.assertIn("paró solo en la vuelta 3 de 6", " ".join(r["tips"]))
        with mock.patch.object(trainer, "train_step", wraps=trainer.train_step) as pasos:
            self.assertEqual(self.pide(epochs=6, patience=2, min_epochs=2)["status"], "done")  # ya estaba terminada
        self.assertEqual(pasos.call_count, 0)

    def test_guardar_a_ratos_no_cambia_el_resultado(self):
        """En las vueltas largas se guarda cada cierto tiempo, parando y siguiendo al entrenador: la voz sale identica."""
        ck, pesos = os.path.join(self.d, "voz", "checkpoints", "latest.pt"), []
        for cada in (1e9, 0.0):  # nunca, o tras cada paso
            shutil.rmtree(os.path.join(self.d, "voz"), ignore_errors=True)
            with mock.patch.object(autovoice, "SAVE_SECONDS", cada), mock.patch.object(trainer, "run", wraps=trainer.run) as veces:
                self.assertEqual(self.pide(epochs=2)["status"], "done")
            pesos.append((torch.load(ck, weights_only=True), veces.call_count))
        (a, una), (b, varias) = pesos
        self.assertEqual((una, varias), (1, a["state"]["global_step"] - 1))  # en el ultimo paso de una vuelta ya guarda el
        self.assertEqual(a["state"]["global_step"], b["state"]["global_step"])
        self.assertTrue(all(torch.equal(v, b["G"][k]) for k, v in a["G"].items()))

    def test_igual_que_la_orden_dataset(self):
        """El dataset que prepara la voz automatica es el mismo que haria la orden dataset con los mismos audios."""
        r = self.pide()
        d2 = os.path.join(self.d, "otra")
        with mock.patch.dict(train_model.CONFIGS, {"40k": TINY}):
            voice_worker.cmd_dataset({"run_dir": d2, "inputs": r["clean_files"], "base_dir": self.d, "device": "cpu"})
        a, b = self.lista(), dataset.read_filelist(os.path.join(d2, "dataset"))
        self.assertEqual((a["train"], a["val"]), (b["train"], b["val"]))
        self.assertEqual({k: v for k, v in a["report"].items() if k != "seconds"}, {k: v for k, v in b["report"].items() if k != "seconds"})
        for carpeta in ("0_gt", "1_16k", "2a_f0", "2b_f0nsf", "3_feature768"):
            for f in os.listdir(os.path.join(d2, "dataset", carpeta)):
                with open(os.path.join(d2, "dataset", carpeta, f), "rb") as x, open(os.path.join(self.d, "voz", "dataset", carpeta, f), "rb") as y:
                    self.assertEqual(x.read(), y.read(), f)

    def test_pausar_el_dataset_y_el_entrenamiento_de_verdad(self):
        for fase, valor in (("dataset", 0.4), ("train", 0.3)):
            hecho = []

            def emit(fase=fase, valor=valor, hecho=hecho, **k):
                self.salida.append(k)
                if k["event"] == "auto" and k["phase"] == fase and k["phase_value"] >= valor and not hecho:
                    hecho.append(1)
                    open(os.path.join(self.d, "pausa"), "w").close()

            with self.subTest(fase=fase):
                with mock.patch.object(voice_worker, "emit", emit):
                    r = self.pide()
                self.assertEqual((r["status"], r["phase"]), ("paused", fase))
        ck = torch.load(os.path.join(self.d, "voz", "checkpoints", "latest.pt"), weights_only=True)["state"]["global_step"]
        self.assertGreater(ck, 0)
        with mock.patch.object(trainer, "train_step", wraps=trainer.train_step) as pasos:
            r = self.pide()
        self.assertEqual(r["status"], "done")
        fin = torch.load(os.path.join(self.d, "voz", "checkpoints", "latest.pt"), weights_only=True)["state"]["global_step"]
        self.assertEqual(pasos.call_count, fin - ck, "tiene que seguir por el paso siguiente, ni repetir ni saltarse")

    def test_las_funciones_del_dataset_siguen_siendo_las_mismas(self):
        self.assertTrue(commands_auto.dataset_fits(dataset))
        with mock.patch.object(dataset, "split_ids", lambda otra, cosa: None):
            self.assertFalse(commands_auto.dataset_fits(dataset))
            with mock.patch.object(voice_worker, "cmd_dataset", side_effect=lambda r: voice_worker.emit(event="result", train_pieces=3)) as c:
                t = commands_auto.WorkerTools(voice_worker, {"run_dir": self.d, "base_dir": self.d})
                self.assertEqual(t.make_dataset(["a.wav"], "40k", self.d, {}, None, lambda *a: None, None), {"train_pieces": 3})
                self.assertEqual(c.call_args[0][0]["inputs"], ["a.wav"])

    def test_sin_memoria_en_la_gpu_se_repite_en_la_cpu(self):
        t = commands_auto.WorkerTools(voice_worker, {"stems_dir": self.d})
        t._device = "cuda"
        usados = []

        def run(dev):
            usados.append(dev)
            if dev == "cuda":
                raise torch.cuda.OutOfMemoryError("CUDA out of memory")
            return 7

        self.assertEqual((t._try_gpu(run), usados), (7, ["cuda", "cpu"]))
        self.assertIn("sin memoria", self.salida[-1]["message"])
        # Lo que no cabe no se intenta en cada bloque, ni se repite el aviso.
        usados.clear()
        t._try_gpu(run, "red")
        n = len(self.salida)
        t._try_gpu(run, "red")
        self.assertEqual((usados, len(self.salida)), (["cuda", "cpu", "cpu"], n))
        # Al minuto se vuelve a probar: puede que solo la estuviera usando otro programa un momento.
        t._no_room["red"] -= 61
        self.assertEqual(t._try_gpu(lambda dev: dev, "red"), "cuda")


class ProcesoTest(unittest.TestCase):
    """La orden de verdad, en su proceso, como la lanza la app."""

    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.d = t.name

    def lanza(self, orden, req):
        p = os.path.join(self.d, "peticion.json")
        with open(p, "w") as f:
            json.dump(req, f)
        return subprocess.Popen([sys.executable, "-I", os.path.join(WORKER, "voice_worker.py"), orden, p], stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def test_sin_permiso(self):
        for orden in ("auto", "clean"):
            pr = self.lanza(orden, {"run_dir": self.d, "sources": ["x.wav"], "input": "x.wav", "output": "y.wav"})
            out, _ = pr.communicate(timeout=120)
            e = json.loads(out.splitlines()[-1])
            self.assertEqual((pr.returncode, e["event"]), (1, "error"))
            self.assertIn("Falta el permiso", e["message"])

    def test_limpiar_un_audio_suelto(self):
        a, b = os.path.join(self.d, "a.wav"), os.path.join(self.d, "b.wav")
        v, _ = sa.voz(75, SR, semilla=5, nivel_db=-35)
        with WavWriter(a, SR) as w:
            w.write(sa.suma(v, sa.ruido("rosa", 75, SR), 20)[0])
        antes = leido(a)
        # Sin mirar el eco: esta voz sintetica es tan regular que, con ruido, lo parece. Las de verdad no.
        req = {"input": a, "output": b, "music": "no", "noise": "sí", "echo": "no", "consent": PERMISO, "threads": 2}
        out, _ = self.lanza("clean", req).communicate(timeout=120)
        r = json.loads(out.splitlines()[-1])
        self.assertEqual((r["event"], r["status"], wav_info(b)["frames"]), ("result", "done", 75 * SR))
        with WavReader(b) as w:
            y = w.read(0, 75 * SR)[:, 0]
        self.assertGreater(sa.si_sdr(y, v), 21)
        self.assertAlmostEqual(20 * np.log10(sa.nivel(y)), -20, delta=1.5)
        self.assertEqual(leido(a), antes)
        # Si ya hay un archivo con ese nombre, se numera: puede ser de la persona.
        ya = leido(b)
        out, _ = self.lanza("clean", req).communicate(timeout=120)
        self.assertEqual(json.loads(out.splitlines()[-1])["output"], os.path.join(self.d, "b (2).wav"))
        self.assertEqual(leido(b), ya)
        out, _ = self.lanza("clean", dict(req, output=a)).communicate(timeout=120)
        self.assertIn("encima del audio original", json.loads(out.splitlines()[-1])["message"])
        self.assertEqual(leido(a), antes)
        # Un archivo que no vale lo dice, con lo que hay que hacer, y no deja nada escrito.
        malo, nada = os.path.join(self.d, "malo.wav"), os.path.join(self.d, "nada.wav")
        with open(malo, "w") as f:
            f.write("esto no es audio")
        out, _ = self.lanza("clean", dict(req, input=malo, output=nada)).communicate(timeout=120)
        self.assertEqual(json.loads(out.splitlines()[-1])["message"], "No se puede leer: no es un archivo WAV. Vuelve a descargarlo o conviértelo a WAV.")
        self.assertFalse(os.path.exists(nada) or os.path.exists(nada + ".tmp"))

    def test_cancelar_en_menos_de_2_segundos(self):
        a, flag = os.path.join(self.d, "a.wav"), os.path.join(self.d, "cancela")
        with WavWriter(a, SR) as w:
            w.write(np.tile(sa.voz(40, SR)[0], 10))
        pr = self.lanza("clean", {"input": a, "output": os.path.join(self.d, "b.wav"), "music": "no", "echo": "sí", "consent": PERMISO, "cancel_file": flag, "threads": 2})
        for line in pr.stdout:  # hasta que este en plena limpieza
            if b"Limpiando" in line:
                break
        open(flag, "w").close()
        t = time.monotonic()
        fin = json.loads(pr.communicate(timeout=30)[0].splitlines()[-1])
        self.assertLess(time.monotonic() - t, 2.0)
        self.assertEqual((fin["event"], fin["status"], pr.returncode), ("result", "cancelled", 0))
        self.assertFalse(os.path.exists(flag))
        self.assertEqual(sorted(os.listdir(self.d)), ["a.wav", "peticion.json"])  # nada a medias


@unittest.skipUnless(BASE and STEMS and os.path.isfile(STEMS), "SURGE_VOICE_BASE y SURGE_STEMS_MODEL no apuntan a los modelos")
class ModelosTest(unittest.TestCase):
    def test_medir_este_ordenador(self):
        t = commands_auto.WorkerTools(voice_worker, {"base_dir": BASE, "stems_dir": os.path.dirname(STEMS), "device": "cpu"})
        t.check_ready()
        self.assertTrue(t.stems_ready())
        self.assertGreater(t.time_separation(), 0.01)
        carga, analiza = t.time_features()
        self.assertGreater(min(carga, analiza), 0.001)


if __name__ == "__main__":
    unittest.main()
