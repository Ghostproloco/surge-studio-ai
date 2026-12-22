"""Pruebas de las órdenes «sing», «sing-check» y «sing-get» (python -m unittest desde ai/worker).

La descarga se prueba contra un servidor local que corta la conexión a propósito; cancelar, con procesos de verdad. La
prueba que canta de principio a fin necesita los modelos: SURGE_VOICE_BASE (HuBERT) y SURGE_GUIDE_DIR (voz guía). Si no
están, se omite.
"""
import copy
import errno
import hashlib
import http.server
import json
import os
import re
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import types
import unittest
import urllib.error
import zipfile
from unittest import mock

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
WORKER = os.path.dirname(HERE)
sys.path.insert(0, WORKER)

from surge_voice import commands_sing as cs, guide, pipeline, singer, surgevoice, synth  # noqa: E402
from surge_voice.autobase import UserError, no_memory  # noqa: E402
from surge_voice.wavstream import WavReader  # noqa: E402
from tests.test_singer import line  # noqa: E402
from tests.test_voice import CFG_SMALL, FakeHubert, make_rvc_ckpt  # noqa: E402

BASE, GUIDE = os.environ.get("SURGE_VOICE_BASE", ""), os.environ.get("SURGE_GUIDE_DIR", "")
HAS_MODELS = bool(BASE) and os.path.isfile(os.path.join(BASE, "hubert_base.tensors.pt")) and bool(GUIDE) and not guide.broken(GUIDE)
DATA = {"manifest.json": b"{}" * 40, "assets/voices.json": b"voces" * 9, "litert/red.tflite": bytes(range(256)) * 4000}
SLEEP = time.sleep  # el del servidor: las pruebas anulan el otro para no esperar entre intentos
FILES = {n: (len(b), hashlib.sha256(b).hexdigest()) for n, b in DATA.items()}


class Server:
    """Sirve DATA. `cuts`: por archivo, cuántos bytes deja pasar en cada petición antes de colgar. `portal`: la página con la que
    contesta a todo la wifi de un hotel. `total`: lo que dice medir el archivo entero cuando se le pide seguir."""

    def __init__(self, ranges=True, cuts=None, slow=0.0, data=None, portal=None, total=None):
        self.ranges, self.cuts, self.slow, self.data, self.asked = ranges, cuts or {}, slow, data or DATA, []
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                name = self.path.lstrip("/")
                asked = self.headers.get("Range")
                outer.asked.append((name, asked, self.headers.get("User-Agent")))
                if portal:
                    self.send_response(200)
                    for k, v in portal.items():
                        self.send_header(k, v)
                    self.end_headers()
                    self.wfile.write(b"<html>Entra en nuestra wifi</html>")
                    return
                body = outer.data.get(name)
                if body is None:
                    self.send_error(404)
                    return
                start = int(re.match(r"bytes=(\d+)-", asked)[1]) if asked and outer.ranges else 0
                self.send_response(206 if start else 200)
                self.send_header("Content-Length", str(len(body) - start))
                if start and total:
                    self.send_header("Content-Range", "bytes %d-%d/%d" % (start, len(body) - 1, total))
                self.end_headers()
                left = outer.cuts.get(name) or []
                body = body[start: start + left.pop(0)] if left else body[start:]
                for i in range(0, len(body), 16384):
                    self.wfile.write(body[i: i + 16384])
                    SLEEP(outer.slow)
                self.close_connection = True

            def log_message(self, *a):
                pass

        self.http = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.http.handle_error = lambda *a: None  # al cancelar, el cliente cuelga: es lo que se prueba
        self.url = "http://127.0.0.1:%d/" % self.http.server_address[1]
        threading.Thread(target=self.http.serve_forever, daemon=True).start()

    def close(self):
        self.http.shutdown()
        self.http.server_close()


class Here(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dir = temp.name
        self.guide = os.path.join(self.dir, "guía")
        for target, name, value in ((guide, "FILES", FILES), (cs.time, "sleep", lambda s: None)):
            patch = mock.patch.object(target, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        self.events = []
        self.worker = types.SimpleNamespace(emit=lambda **e: self.events.append(e))

    def serve(self, **how):
        server = Server(**how)
        self.addCleanup(server.close)
        return server

    def get(self, server, **more):
        cs.cmd_get(self.worker, dict({"guide_dir": self.guide, "url": server.url}, **more))
        return self.events[-1]

    def put(self, name, data):
        path = os.path.join(self.guide, *name.split("/"))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def content(self):
        out = {}
        for folder, _, names in os.walk(self.guide):
            for n in names:
                with open(os.path.join(folder, n), "rb") as f:
                    out[os.path.relpath(os.path.join(folder, n), self.guide).replace(os.sep, "/")] = f.read()
        return out


class CheckTest(Here):
    def test_dice_lo_que_falta(self):
        s = cs.check(self.guide)
        self.assertEqual([f["name"] for f in s["files"]], list(FILES))
        self.assertAlmostEqual(s["download_mb"], sum(map(len, DATA.values())) / 1e6, 1)
        self.assertFalse(s["ready"])
        self.put("litert/red.tflite.part", DATA["litert/red.tflite"][:1000000])  # lo ya bajado no se cuenta otra vez
        self.assertAlmostEqual(cs.check(self.guide)["download_mb"], (sum(map(len, DATA.values())) - 1000000) / 1e6, 1)
        for n, b in DATA.items():
            self.put(n, b)
        s = self.with_packages(cs.wanted())
        self.assertEqual((s["ready"], s["files"], s["download_mb"], s["missing"]), (True, [], 0.0, []))
        self.assertEqual(s["message"], "Todo listo para cantar letras.")
        s = self.with_packages(dict(cs.wanted(), **{"ai-edge-litert": ""}))
        self.assertEqual((s["ready"], s["missing"], s["install_mb"]), (False, ["ai-edge-litert"], cs.PIP_MB))
        self.assertRegex(s["message"], "Falta una pieza")
        self.assertNotIn("--force-reinstall", s["install_args"])
        self.assertFalse(cs.check("")["ready"])

    def with_packages(self, versions, works=True):
        with mock.patch.object(cs, "installed", return_value={n: versions[n] for n in cs.PACKAGES}), mock.patch.object(cs, "works", return_value=works, create=True):
            return cs.check(self.guide)

    def test_una_pieza_rota_o_de_otra_version_se_vuelve_a_poner(self):
        """Constar como instalada no basta, y a lo que consta pip no le toca nada: «Instalar» no arreglaría nunca."""
        for n, b in DATA.items():
            self.put(n, b)
        for versions, works in ((cs.wanted(), False), (dict(cs.wanted(), **{"ai-edge-litert": "2.1.0"}), True)):
            s = self.with_packages(versions, works)
            self.assertEqual((s["ready"], s["missing"]), (False, ["ai-edge-litert"]))
            self.assertIn("--force-reinstall", s["install_args"])
            self.assertEqual(s["install_args"][-2:], ["-r", cs.REQUIREMENTS])
            self.assertRegex(s["message"], "está dañada o es de otra versión. Pulsa instalar")
            self.assertGreater(s["install_mb"], cs.PIP_MB)  # esta vez NumPy también se baja

    def test_que_arranca_se_comprueba_abriendola(self):
        broken = os.path.join(self.dir, "ai_edge_litert")
        os.makedirs(broken)
        code = "import sys; sys.path[:0] = [%r, %r]; from surge_voice import commands_sing as c; c.installed = c.wanted; s = c.check(''); print(s['missing'])" % (self.dir, WORKER)
        # Bien; con un archivo que no carga; y con una biblioteca cortada, que cierra el programa sin dar ni un error.
        for text, want in (("", []), ("raise ImportError('DLL load failed')", ["ai-edge-litert"]), ("import os; os.abort()", ["ai-edge-litert"])):
            for name in ("__init__.py", "interpreter.py"):
                with open(os.path.join(broken, name), "w", encoding="utf-8") as f:
                    f.write(text if name == "interpreter.py" else "")
            run = subprocess.run([sys.executable, "-B", "-I", "-c", code], capture_output=True, text=True)
            self.assertEqual(run.stdout.strip(), str(want), run.stderr[-300:])

    def test_lo_poco_que_falta_no_es_cero(self):
        for n, b in DATA.items():
            if n != "manifest.json":
                self.put(n, b)
        self.assertEqual(self.with_packages(cs.wanted())["message"], "Falta descargar la voz guía: menos de 1 MB.")

    def test_sin_el_motor_tambien_contesta(self):
        code = "import sys; sys.modules['numpy'] = None; sys.path.insert(0, %r); from surge_voice import commands_sing as c; print(c.check('')['ready'])" % WORKER
        run = subprocess.run([sys.executable, "-I", "-c", code], capture_output=True, text=True)
        self.assertEqual(run.stdout.strip(), "False", run.stderr[-300:])

    def test_si_falta_la_lista_de_paquetes_se_dice(self):
        """Un instalador al que se le olvida requirements-guia.txt: pulsar «Instalar» no haría nada y no se sabría por qué."""
        with mock.patch.object(cs, "REQUIREMENTS", os.path.join(HERE, "no-existe.txt")):
            with mock.patch.object(cs, "installed", return_value=dict.fromkeys(cs.PACKAGES, "")), self.assertRaisesRegex(UserError, "Vuelve a descargar el programa"):
                cs.check(self.guide)
            self.assertEqual(self.with_packages(dict.fromkeys(cs.PACKAGES, "1"))["missing"], [])  # con todo instalado, ya no hace falta

    def test_lista_fijada_y_a_juego_con_el_motor(self):
        with open(cs.REQUIREMENTS, encoding="utf-8") as f:
            text = f.read()
        blocks = re.findall(r"^([A-Za-z0-9_.-]+)==([0-9][\w.]*)[^\n]*\\\n((?:    --hash=sha256:[0-9a-f]{64}(?: \\)?\n?)+)", text, re.M)
        self.assertEqual({n for n, _, _ in blocks}, {*cs.PACKAGES, "colorama"})  # todos con su huella
        self.assertIn("--only-binary=:all:", text)
        with open(os.path.join(WORKER, "requirements.txt"), encoding="utf-8") as f:
            engine = dict(re.findall(r"^([A-Za-z0-9_.-]+)==([0-9][\w.]*)", f.read(), re.M))
        for name, version, _ in blocks:
            self.assertEqual(engine.get(name, version), version, name)
        args = cs.check("")["install_args"]
        self.assertEqual(args[:3] + args[-2:], ["-m", "pip", "install", "-r", cs.REQUIREMENTS])

    def test_archivos_de_verdad_fijados(self):
        mock.patch.stopall()
        self.assertEqual(sum(size for size, _ in guide.FILES.values()), 148283174)
        self.assertTrue(all(re.fullmatch("[0-9a-f]{64}", sha) for _, sha in guide.FILES.values()))
        self.assertRegex(guide.URL, r"^https://huggingface\.co/.*/resolve/[0-9a-f]{40}/")  # una versión, no «la última»


class GetTest(Here):
    def test_baja_todo_y_solo_lo_que_falta(self):
        self.put("manifest.json", DATA["manifest.json"])
        server = self.serve()
        out = self.get(server)
        self.assertEqual((out["event"], out["status"], out["files"]), ("result", "done", []))
        self.assertEqual([a[0] for a in server.asked], list(FILES)[1:])
        self.assertEqual({a[2] for a in server.asked}, {cs.AGENT})
        got = self.content()
        self.assertEqual({n: got[n] for n in FILES}, DATA)
        self.assertFalse([n for n in got if n.endswith(".part")])
        steps = [e["value"] for e in self.events if e["event"] == "progress"]
        self.assertEqual((steps, steps[-1]), (sorted(steps), 1.0))

    def test_si_se_corta_sigue_por_donde_iba(self):
        server = self.serve(cuts={"litert/red.tflite": [300000, 200000]})
        self.get(server)
        self.assertEqual([a[1] for a in server.asked if a[0] == "litert/red.tflite"], [None, "bytes=300000-", "bytes=500000-"])
        self.assertEqual(self.content()["litert/red.tflite"], DATA["litert/red.tflite"])

    def test_servidor_que_no_sabe_seguir(self):
        server = self.serve(ranges=False, cuts={"litert/red.tflite": [300000]})
        self.get(server)
        self.assertEqual(self.content()["litert/red.tflite"], DATA["litert/red.tflite"])

    def test_si_no_hay_manera_lo_dice_y_guarda_lo_bajado(self):
        server = self.serve(cuts={"litert/red.tflite": [100000] + [0] * 9})
        with self.assertRaisesRegex(UserError, "se ha cortado la conexión.*seguirá por donde iba"):
            self.get(server)
        self.assertEqual(len(self.content()["litert/red.tflite.part"]), 100000)
        self.assertNotIn("litert/red.tflite", self.content())
        again = self.serve()
        self.get(again)
        self.assertEqual(again.asked, [("litert/red.tflite", "bytes=100000-", cs.AGENT)])

    def test_la_pagina_de_una_wifi_no_estropea_lo_bajado(self):
        """Lo que ya se había bajado se quedaba en 30 bytes y luego se culpaba a la conexión."""
        for how in ({"portal": {"Content-Type": "text/html; charset=utf-8"}}, {"portal": {"Content-Length": "33"}}, {"total": 5000}):
            self.put("litert/red.tflite.part", DATA["litert/red.tflite"][:100000])
            for n in list(FILES)[:2]:
                self.put(n, DATA[n])
            server = self.serve(**how)
            with self.assertRaisesRegex(UserError, "ha llegado otra cosa.*wifi.*navegador.*seguirá por donde iba"):
                self.get(server)
            self.assertEqual(self.content()["litert/red.tflite.part"], DATA["litert/red.tflite"][:100000], how)
            self.assertEqual(len(server.asked), 1)  # insistir no sirve de nada
        self.get(self.serve(total=len(DATA["litert/red.tflite"])))
        self.assertEqual(self.content()["litert/red.tflite"], DATA["litert/red.tflite"])

    def test_si_contesta_otro_no_se_insiste(self):
        tries = mock.Mock(side_effect=urllib.error.URLError(ssl.SSLCertVerificationError("self-signed certificate")))
        with mock.patch.object(cs.urllib.request, "urlopen", tries), self.assertRaisesRegex(UserError, "no es el servidor.*fecha del ordenador.*wifi"):
            cs.cmd_get(self.worker, {"guide_dir": self.guide})
        self.assertEqual(tries.call_count, 1)

    def test_mientras_reintenta_lo_dice(self):
        self.get(self.serve(cuts={"litert/red.tflite": [300000, 200000]}))
        said = [e["stage"] for e in self.events if "se ha parado" in e.get("stage", "")]
        self.assertEqual(said, ["La descarga se ha parado. Se reintenta en 1 s (2 de 5)", "La descarga se ha parado. Se reintenta en 2 s (3 de 5)"])
        steps = [e["value"] for e in self.events if e["event"] == "progress"]
        self.assertEqual(steps, sorted(steps))

    def test_un_archivo_distinto_no_se_queda(self):
        fake = dict(DATA, **{"litert/red.tflite": DATA["litert/red.tflite"][:-1] + b"X"})
        with self.assertRaisesRegex(UserError, "dañada o no es la oficial"):
            self.get(self.serve(data=fake))
        self.assertFalse([n for n in self.content() if "red" in n])

    def test_no_encontrado_y_sin_sitio(self):
        with self.assertRaisesRegex(UserError, "error 404"):
            self.get(self.serve(data={"manifest.json": DATA["manifest.json"]}))
        with mock.patch.object(cs.shutil, "disk_usage", return_value=types.SimpleNamespace(free=1000)):
            with self.assertRaisesRegex(UserError, "No queda sitio"):
                self.get(self.serve())
        with self.assertRaisesRegex(UserError, "en qué carpeta"):
            cs.cmd_get(self.worker, {})

    def test_lo_que_falla_en_el_disco_dice_que_hacer(self):
        with open(os.path.join(self.dir, "archivo"), "w"):
            pass
        with self.assertRaisesRegex(UserError, "No se puede escribir en la carpeta de la voz guía. Comprueba"):
            cs.cmd_get(self.worker, {"guide_dir": os.path.join(self.dir, "archivo", "guía")})
        full = mock.MagicMock()
        full.__enter__.return_value.write.side_effect = full.write.side_effect = OSError(errno.ENOSPC, "No space left on device")
        with mock.patch.object(cs, "open", create=True, return_value=full), self.assertRaisesRegex(UserError, "No queda sitio en el disco. Libera"):
            self.get(self.serve())
        os.makedirs(os.path.join(self.guide, "manifest.json"))  # algo ocupa su sitio
        with self.assertRaisesRegex(UserError, "No se puede escribir en la carpeta"):
            self.get(self.serve())


# Un trabajador de verdad, en otro proceso, con piezas lentas en lugar de las redes.
CHILD = """
import json, os, sys, time
sys.path.insert(0, %(worker)r)
import voice_worker as w
from surge_voice import commands_sing as cs, guide
if sys.argv[1] == "sing":
    from surge_voice import singer
guide.FILES = {n: tuple(v) for n, v in json.loads(%(files)r).items()}
if sys.argv[1] == "sing":
    import numpy as np
    class Slow:
        voices, range, device = {"ariadne": 5}, None, "cpu"
        def __init__(self, *a): pass
        def open(self): return self
        def sing(self, syllables, voice, mode, seed):
            time.sleep(%(guide)f)
            return np.random.default_rng(1).standard_normal(48000).astype(np.float32) * .1, syllables[0]["notes"][0][0] - .3
        def convert(self, audio, sr, pitch, act, seed, out_sr):
            time.sleep(%(voice)f)
            return np.random.default_rng(1).standard_normal(len(audio) * out_sr // sr).astype(np.float32) * .1
    guide.Guide = cs.Voice = Slow
    real = singer.replace
    singer.replace = lambda a, b: (real(a, b), time.sleep(%(save)f))
    cs.check = lambda folder: {"ready": True}
    w.base_status = lambda folder: {"ready": True}
sys.exit(w.main())
"""


class ProcessTest(Here):
    def start(self, order, req, guide_time=0.0, voice_time=0.0, save_time=0.0):
        path = os.path.join(self.dir, "peticion.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(req, f)
        code = CHILD % {"worker": WORKER, "files": json.dumps(FILES), "guide": guide_time, "voice": voice_time, "save": save_time}
        child = subprocess.Popen([sys.executable, "-I", "-c", code, order, path], stdout=subprocess.PIPE, text=True, encoding="utf-8")
        self.addCleanup(child.stdout.close)
        self.addCleanup(child.kill)
        return child

    def cancel_when(self, child, seen, cancel):
        """Cancela al ver un evento y devuelve (eventos, segundos que ha tardado en irse)."""
        events = []
        for text in child.stdout:
            events.append(json.loads(text))
            if seen(events[-1]):
                break
        with open(cancel, "w"):
            pass
        began = time.monotonic()
        events += [json.loads(t) for t in child.stdout]
        child.wait(10)
        return events, time.monotonic() - began

    def request(self):
        model = os.path.join(self.dir, "voz.pth")
        with open(model, "wb"):
            pass
        parts = [{"id": n, "role": "lead", "output": os.path.join(self.dir, "voces", n + ".wav"), "lines": [line("v1", 1.0), line("v2", 3.0)]} for n in ("principal", "adornos")]
        return {"model": model, "base_dir": self.dir, "guide_dir": self.guide, "seconds": 5, "parts": parts, "cancel_file": os.path.join(self.dir, "cancelar")}

    def test_cancelar_cantando_no_deja_nada(self):
        for stage, guide_time, voice_time in (("guía", 30, 0), ("voz", 0, 30)):
            req = self.request()
            old = req["parts"][0]["output"]
            os.makedirs(os.path.dirname(old), exist_ok=True)
            with open(old, "wb") as f:
                f.write(b"la de antes")
            ready = (lambda e: e.get("state") == "singing" and e["value"] == 0) if stage == "guía" else (lambda e: e.get("state") == "singing" and e["value"] > 0)
            events, took = self.cancel_when(self.start("sing", req, guide_time, voice_time), ready, req["cancel_file"])
            self.assertLess(took, 2.0, stage)
            self.assertEqual(events[-1], {"event": "result", "status": "cancelled", "message": "Cancelado."})
            self.assertEqual(os.listdir(os.path.dirname(old)), ["principal.wav"])
            with open(old, "rb") as f:
                self.assertEqual(f.read(), b"la de antes")  # lo que ya había no se toca
            self.assertFalse(os.path.exists(req["cancel_file"]))

    def test_cancelar_mientras_guarda_no_las_deja_a_medias(self):
        """Con unas voces cambiadas y otras no, la canción quedaba mezclada y se daba por cancelada: a esas alturas, se acaba."""
        req = self.request()
        for p in req["parts"]:
            os.makedirs(os.path.dirname(p["output"]), exist_ok=True)
            with open(p["output"], "wb") as f:
                f.write(b"la de antes")
        first = req["parts"][0]["output"]
        child = self.start("sing", req, save_time=.4)
        while not os.path.exists(first) or os.path.getsize(first) < 1000:  # la primera ya es la nueva
            self.assertIsNone(child.poll())
            SLEEP(.02)
        with open(req["cancel_file"], "w"):
            pass
        events = [json.loads(t) for t in child.stdout]
        self.assertEqual((child.wait(10), events[-1]["status"]), (0, "done"))
        self.assertEqual(sorted(os.listdir(os.path.dirname(first))), ["adornos.wav", "principal.wav"])
        for p in req["parts"]:
            with WavReader(p["output"]) as r:
                self.assertEqual(r.frames, 240000)

    def test_canta_y_avisa_por_la_salida(self):
        req = self.request()
        child = self.start("sing", req)
        events = [json.loads(t) for t in child.stdout]
        self.assertEqual(child.wait(10), 0)
        self.assertEqual((events[-1]["event"], events[-1]["status"], events[-1]["device"]), ("result", "done", "cpu"))
        self.assertEqual([p["id"] for p in events[-1]["parts"]], ["principal", "adornos"])
        self.assertEqual(sum(e.get("state") == "done" for e in events), 4)
        for p in req["parts"]:
            with WavReader(p["output"]) as r:
                self.assertEqual((r.sr, r.channels, r.frames), (48000, 1, 240000))

    def test_cancelar_la_descarga_y_seguir(self):
        server = self.serve(slow=.2)
        cancel = os.path.join(self.dir, "cancelar")
        req = {"guide_dir": self.guide, "url": server.url, "cancel_file": cancel}
        events, took = self.cancel_when(self.start("sing-get", req), lambda e: e.get("value", 0) > .1, cancel)
        self.assertLess(took, 2.0)
        self.assertEqual(events[-1]["status"], "cancelled")
        have = len(self.content()["litert/red.tflite.part"])
        self.assertGreater(have, 0)
        server.slow = 0
        self.get(server)
        self.assertEqual(server.asked[-1][1], "bytes=%d-" % have)
        self.assertEqual(self.content()["litert/red.tflite"], DATA["litert/red.tflite"])

    def test_errores_que_se_entienden(self):
        for change, want in (({"model": "nada.pth"}, "No se encuentra la voz"), ({"parts": []}, "No hay ninguna línea"), ({"out_sr": 44101}, "44101 Hz")):
            child = self.start("sing", dict(self.request(), **change))
            events = [json.loads(t) for t in child.stdout]
            self.assertEqual((child.wait(10), events[-1]["event"]), (1, "error"))
            self.assertRegex(events[-1]["message"], want)


class OrderTest(Here):
    def sing(self, model, **more):
        """Pide una canción con esa voz. La guía, si llega a cantar, falla: «hasta aquí ha llegado»."""
        self.worker.__dict__.update(base_status=lambda b: {"ready": True}, pick_device=lambda p: "cpu", load_voice_model=mock.Mock(side_effect=AssertionError("cargada antes de tiempo")))
        req = dict({"model": model, "guide_dir": self.guide, "parts": [{"id": "principal", "role": "lead", "output": os.path.join(self.dir, "voces", "a.wav"), "lines": [line()]}]}, **more)
        with mock.patch.object(cs, "check", return_value={"ready": True}), mock.patch.object(guide, "Guide", side_effect=UserError("hasta aquí ha llegado")), mock.patch.dict(os.environ):
            cs.cmd_sing(self.worker, req)

    def test_una_voz_danada_se_sabe_antes_de_que_cante_la_guia(self):
        path = os.path.join(self.dir, "Lucía.surgevoice")
        with zipfile.ZipFile(path, "w") as z:
            z.writestr("model.safetensors", b"voz" * 1000)
        with self.assertRaisesRegex(UserError, "hasta aquí ha llegado"):  # entera: sigue, y sin cargarla todavía
            self.sing(path)
        with open(path, "rb") as f:
            whole = f.read()
        for bad in (whole[:-200], whole[:500] + b"??" + whole[502:], b"esto no es una voz", b""):  # cortada, estropeada...
            with open(path, "wb") as f:
                f.write(bad)
            with self.assertRaisesRegex(UserError, "No se puede abrir la voz «Lucía.surgevoice»: el archivo está dañado.*Elige otra"):
                self.sing(path)
        with self.assertRaisesRegex(UserError, "No se encuentra la voz entrenada. Elígela otra vez"):
            self.sing(path + ".no-existe")

    def test_la_gpu_que_no_esta_se_dice_antes_de_cantar(self):
        path = os.path.join(self.dir, "voz.pth")
        with open(path, "wb") as f:
            f.write(b"formato de antes")

        def none(pref):
            raise ValueError("PyTorch no encuentra una GPU")

        self.worker.__dict__.update(base_status=lambda b: {"ready": True}, pick_device=none)
        with mock.patch.object(cs, "check", return_value={"ready": True}), self.assertRaisesRegex(UserError, "no encuentra una GPU"):
            cs.cmd_sing(self.worker, {"model": path, "guide_dir": self.guide, "device": "cuda", "parts": []})

    def test_sin_memoria_se_reconoce_tambien_en_la_voz_guia(self):
        for text in ("Mmap of '5' at offset '0' failed with error '12'.", "failed to create XNNPACK runtime", "XNNPack delegate failed to reshape runtime", "[enforce fail] DefaultCPUAllocator: can't allocate memory"):
            self.assertTrue(no_memory(RuntimeError(text)), text)
        self.assertFalse(no_memory(RuntimeError("Mmap of '5' failed with error '2'")))

    def test_un_pth_antiguo_no_es_un_zip_y_vale(self):
        path = os.path.join(self.dir, "voz.pth")
        with open(path, "wb") as f:
            f.write(b"formato de antes")
        with self.assertRaisesRegex(UserError, "hasta aquí ha llegado"):
            self.sing(path)
        with self.assertRaisesRegex(UserError, "El índice de esta voz falta"):
            self.sing(path, index=os.path.join(self.dir, "no-existe.index"))


class VoiceTest(unittest.TestCase):
    """La conversión de verdad, con un sintetizador pequeño sin entrenar y un HuBERT de mentira."""

    def setUp(self):
        import io

        import torch

        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        self.synth, info = synth.load_rvc_model(torch.load(io.BytesIO(raw), weights_only=True))
        self.said, self.info = [], info
        self.index, self.limits = None, mock.Mock()
        # Lo que «oye» HuBERT, siempre igual y sin tocar el azar de PyTorch, que aquí también se prueba.
        self.hubert = types.SimpleNamespace(to=mock.Mock(), extract=lambda wav, version: torch.from_numpy(self.feats(n=(wav.shape[1] - 400) // 320 + 1))[None])
        self.base = mock.Mock(return_value=(self.hubert, None))
        worker = types.SimpleNamespace(pick_device=lambda p: "cpu", apply_gpu_limits=self.limits, _voice_range=lambda r, m: None, is_oom=lambda e: "out of memory" in str(e),
                                       load_voice_model=lambda p: (self.synth, self.info, self.index, None), _load_base=self.base)
        self.open = lambda **req: cs.Voice(worker, dict({"model": "", "base_dir": "", "threads": 1}, **req), lambda **e: self.said.append(e)).open()

    def feats(self, dim=768, n=60):
        return np.random.default_rng(5).standard_normal((n, dim)).astype(np.float32) * .1

    def file_index(self, dim=768):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = os.path.join(folder.name, "índice de Iñigo.index")
        with open(path, "wb") as f:
            f.write(surgevoice.index_to_bytes(surgevoice.build_index(self.feats(dim))[0]))
        return path

    def sound(self, frames=200):
        audio = np.random.default_rng(1).standard_normal(frames * 240).astype(np.float32) * .05
        pitch = np.where((np.arange(frames) % 50) < 40, np.linspace(120, 240, frames), 0)
        return audio, pitch, np.ones(frames)

    def test_el_tono_que_se_le_da_es_el_que_canta(self):
        audio, pitch, act = self.sound()
        with mock.patch.object(self.synth, "infer", wraps=self.synth.infer) as infer:
            y = self.open().convert(audio, 24000, pitch, act, 3, 48000)
        self.assertEqual(len(y), 200 * 480)
        self.assertTrue(np.isfinite(y).all())
        sent = infer.call_args.args[3][0].numpy()
        m = int(singer.PAD * 100)
        sent, pitch = sent[m: m + 195], pitch[:195]     # RVC se deja siempre las dos últimas tramas
        np.testing.assert_array_equal(sent > 0, pitch > 0)
        ratio = sent[pitch > 0] / pitch[pitch > 0]
        self.assertLess(np.abs(ratio - 1).max(), .07)   # solo la ondulación que quita los tonos fijos
        self.assertGreater(np.std(ratio), .005)         # y esa no falta

    def test_calla_donde_se_le_dice(self):
        audio, pitch, act = self.sound()
        act[80:120] = 0
        y = self.open().convert(audio, 24000, pitch, act, 3, 48000)
        self.assertTrue((y[82 * 480: 117 * 480] == 0).all())
        self.assertGreater(np.abs(y[30 * 480: 60 * 480]).max(), 0)

    def test_sin_memoria_en_la_grafica_sigue_en_la_cpu(self):
        voice, sound = self.open(), self.sound(100)
        want = voice.convert(*(sound[0], 24000, *sound[1:]), 3, 48000)
        voice.device, real, turns = "cuda", voice._convert, []

        def full(*a):
            turns.append(voice.device)
            if voice.device == "cuda":
                raise RuntimeError("CUDA out of memory")
            return real(*a)

        with mock.patch.object(voice, "_convert", full):
            got = voice.convert(sound[0], 24000, *sound[1:], 3, 48000)
        np.testing.assert_array_equal(got, want)
        self.assertEqual((turns, voice.device), (["cuda", "cpu"], "cpu"))
        self.hubert.to.assert_called_once_with("cpu")  # si se queda en la gráfica, la CPU no puede usarlo
        self.assertRegex(self.said[0]["message"], "sin memoria.*CPU")

    def test_sin_sitio_en_la_grafica_al_abrirla_sigue_en_la_cpu(self):
        where = []

        def to(device):
            where.append(device)
            if device == "cuda":
                raise RuntimeError("CUDA out of memory. Tried to allocate 20.00 MiB")

        worker = types.SimpleNamespace(pick_device=lambda p: "cuda", apply_gpu_limits=self.limits, _voice_range=lambda r, m: None, is_oom=lambda e: "out of memory" in str(e),
                                       load_voice_model=lambda p: (types.SimpleNamespace(to=to), self.info, None, None), _load_base=self.base)
        req = {"model": "", "base_dir": "", "threads": 1}
        voice = cs.Voice(worker, dict(req), lambda **e: self.said.append(e)).open()
        self.assertEqual((where, voice.device), (["cuda", "cpu"], "cpu"))
        self.assertEqual(self.base.call_args.args[1], "cpu")
        self.assertRegex(self.said[0]["message"], "no tiene sitio.*CPU")
        with self.assertRaises(RuntimeError):  # ha dicho que no se cambie
            cs.Voice(worker, dict(req, cpu_fallback=False), lambda **e: None).open()

    def test_lo_que_viene_mal_se_dice_y_sin_esperar_a_hubert(self):
        self.info = dict(self.info, f0=0)
        with self.assertRaisesRegex(UserError, "Esta voz no sabe entonar. Elige otra o vuelve a entrenarla."):
            self.open()
        self.info["f0"] = 1
        with self.assertRaisesRegex(UserError, "El índice no es de esta voz. Elige el suyo"):
            self.open(index=self.file_index(256))
        path = self.file_index()
        with open(path, "r+b") as f:
            f.truncate(300)
        for bad in (path, path + ".no-existe"):
            with self.assertRaisesRegex(UserError, "El índice de esta voz falta o está dañado. Elige otro o quítalo"):
                self.open(index=bad)
        self.base.assert_not_called()
        self.open()
        self.base.assert_called_once()

    def test_una_voz_danada_se_dice_en_claro(self):
        bad = types.SimpleNamespace(pick_device=lambda p: "cpu", load_voice_model=mock.Mock(side_effect=ValueError("El archivo .surgevoice esta danado (no es un ZIP valido).")))
        with self.assertRaisesRegex(UserError, "No se puede abrir la voz «Lucía.surgevoice»: el archivo está dañado.*Elige otra"):
            cs.Voice(bad, {"model": os.path.join("voces", "Lucía.surgevoice"), "base_dir": ""}, None).open()
        bad.load_voice_model.side_effect = MemoryError()  # esto no es que esté dañada
        with self.assertRaises(MemoryError):
            cs.Voice(bad, {"model": "a.pth", "base_dir": ""}, None).open()

    def test_el_indice_cuenta_lo_que_se_le_pida(self):
        def heard(**req):
            """Lo que se le da a la voz para que lo diga, ya acercado a su forma de decirlo."""
            sound = self.sound(100)
            with mock.patch.object(self.synth, "infer", wraps=self.synth.infer) as infer:
                self.open(**req).convert(sound[0], 24000, *sound[1:], 3, 48000)
            return infer.call_args.args[0].numpy()

        plain, path = heard(), self.file_index()
        np.testing.assert_array_equal(heard(index=path, index_rate=0), plain)
        usual, much = heard(index=path), heard(index=path, index_rate=1)
        self.assertGreater(np.abs(usual - plain).max(), .01)
        np.testing.assert_allclose(much - plain, 2 * (usual - plain), atol=1e-5)
        self.index = surgevoice.build_index(self.feats())[0]  # el que viene dentro de la voz manda
        np.testing.assert_array_equal(heard(index="otro.index"), usual)

    def test_lo_que_pide_la_app_llega_al_conversor(self):
        sound = self.sound(100)
        for req, want in (({}, (.5, .33, .25, 0)), ({"index_rate": .7, "protect": .2, "rms_mix": .9, "speaker": 0}, (.7, .2, .9, 0))):
            voice = self.open(**req)
            with mock.patch.object(voice.converter, "render", wraps=voice.converter.render) as render:
                voice.convert(sound[0], 24000, *sound[1:], 41, 48000)
            self.assertEqual(render.call_args.args[6:11], (*want, 41))
        a, b, c = (self.open().convert(sound[0], 24000, *sound[1:], seed, 48000) for seed in (1, 1, 2))
        np.testing.assert_array_equal(a, b)
        self.assertGreater(np.abs(a - c).max(), 1e-3)  # otra toma, otro azar

    def test_tope_de_memoria_de_la_grafica(self):
        self.open(vram_fraction=.7)
        self.limits.assert_called_once_with(mock.ANY, "cpu")
        self.assertEqual(self.limits.call_args.args[0]["vram_fraction"], .7)

    def test_el_margen_se_elige_y_lo_de_siempre_no_cambia(self):
        audio, _, _ = self.sound()
        conv = pipeline.Converter(FakeHubert(), None, "cpu")
        usual, short = conv.prepare(audio, 24000, False, {}), conv.prepare(audio, 24000, False, {}, pad=.3)
        self.assertEqual((len(usual["pad"]), len(short["pad"])), (32000 + 32000, 32000 + 9600))
        np.testing.assert_array_equal(usual["pad"][16000:48000], short["pad"][4800:36800])


@unittest.skipUnless(HAS_MODELS, "faltan los modelos (SURGE_VOICE_BASE y SURGE_GUIDE_DIR)")
class RealSingTest(unittest.TestCase):
    """De la petición al WAV por el trabajador de verdad. La voz es un sintetizador sin entrenar: suena a ruido, pero todo
    lo demás (guía, HuBERT, tono, tiempos, pista) es lo real."""

    def test_de_la_peticion_al_wav(self):
        with tempfile.TemporaryDirectory() as folder:
            model = os.path.join(folder, "voz de prueba.pth")
            with open(model, "wb") as f:
                f.write(make_rvc_ckpt(CFG_SMALL, "v2", 1)[1])
            lines = [line("v1", 1.0, d=.3), line("v2", 3.2, d=.3)]
            lines[1]["syllables"][0]["phones"] = ["q"]
            req = {"model": model, "index": "", "base_dir": BASE, "guide_dir": GUIDE, "out_sr": 44100, "seconds": 5.0, "accent": "latino", "guide_voice": "auto", "seed": 1, "device": "cpu",
                   "precision": "auto", "threads": 2, "style": {"glide": .3, "vibrato": .3, "tune": .3, "energy": .6, "breath": .5, "loose": .2},
                   "parts": [{"id": "principal", "role": "lead", "output": os.path.join(folder, "principal.wav"), "lines": copy.deepcopy(lines)}]}
            path = os.path.join(folder, "p.json")
            with open(path, "w", encoding="utf-8") as f:
                json.dump(req, f)
            run = subprocess.run([sys.executable, "-I", os.path.join(WORKER, "voice_worker.py"), "sing", path], capture_output=True, text=True, encoding="utf-8", timeout=600)
            events = [json.loads(t) for t in run.stdout.splitlines()]
            self.assertEqual((run.returncode, events[-1].get("status")), (0, "done"), run.stderr[-500:])
            self.assertEqual((events[-1]["parts"][0]["lines"], events[-1]["failed"]), (1, 1))  # la segunda está mal hecha a propósito
            with WavReader(req["parts"][0]["output"]) as r:
                y, sr = r.read(0, r.frames)[:, 0], r.sr
            self.assertEqual((sr, len(y)), (44100, 220500))
            self.assertGreater(np.abs(y[int(1.05 * sr): int(2.1 * sr)]).max(), .01)
            self.assertTrue((y[int(2.5 * sr):] == 0).all())


if __name__ == "__main__":
    unittest.main()
