"""El proceso del motor de voz: prioridad de los trabajos largos y que no siga solo si SURGE se cierra."""
import os
import signal
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Un "motor" cuyo trabajo es dormir: aqui se prueba el proceso, no el calculo.
SLEEPER = """
import json, os, sys, time
sys.path.insert(0, {here!r})
import voice_worker as w
def work(req):
    print(json.dumps({{"nice": os.nice(0), "omp": os.environ.get("OMP_WAIT_POLICY"), "torch": "torch" in sys.modules}}), flush=True)
    time.sleep(req["seconds"])
w.COMMANDS["train"] = w.COMMANDS["check"] = work
sys.argv = ["voice_worker.py", {order!r}, {req!r}]
sys.exit(w.main())
"""


def alive(pid):
    try:
        os.kill(pid, 0)
    except OSError:
        return False
    try:
        with open("/proc/%d/stat" % pid) as f:
            return f.read().rsplit(")", 1)[1].split()[0] != "Z"
    except OSError:
        return False


@unittest.skipIf(os.name == "nt", "usa procesos de POSIX")
class ProcessTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)

    def code(self, order, seconds):
        req = os.path.join(self.dir.name, "req.json")
        with open(req, "w") as f:
            f.write('{"seconds": %g}' % seconds)
        return SLEEPER.format(here=HERE, order=order, req=req)

    def run_order(self, order, **env):
        clean = {k: v for k, v in os.environ.items() if k not in ("OMP_WAIT_POLICY", "SURGE_APP_PID")}
        out = subprocess.run([sys.executable, "-c", self.code(order, 0)], env={**clean, **env}, capture_output=True, text=True, timeout=60)
        self.assertEqual(out.returncode, 0, out.stderr[-600:])
        import json

        return json.loads(out.stdout.splitlines()[0])

    def test_solo_los_largos_ceden_el_paso(self):
        base = os.nice(0)
        long, short = self.run_order("train"), self.run_order("check")
        self.assertEqual((long["nice"], long["omp"]), (min(19, base + 5), "PASSIVE"))
        self.assertEqual((short["nice"], short["omp"]), (base, None))
        self.assertFalse(long["torch"], "torch ya estaba cargado: OMP_WAIT_POLICY no le llega")
        self.assertEqual(self.run_order("train", OMP_WAIT_POLICY="ACTIVE")["omp"], "ACTIVE")  # lo que diga quien lo lanza

    def launch(self, app_pid):
        """Una 'aplicacion' que lanza el motor y espera. Devuelve ella y el proceso del motor."""
        app = subprocess.Popen(
            [sys.executable, "-c",
             "import os, subprocess, sys, time\n"
             "p = subprocess.Popen([sys.executable, '-c', %r], env=dict(os.environ, SURGE_APP_PID=%s), stdout=subprocess.PIPE)\n"
             "p.stdout.readline()\nprint(p.pid, flush=True)\ntime.sleep(60)" % (self.code("train", 40), app_pid)],
            stdout=subprocess.PIPE, text=True)
        self.addCleanup(app.stdout.close)
        worker = int(app.stdout.readline())
        self.addCleanup(lambda: alive(worker) and os.kill(worker, signal.SIGKILL))
        self.addCleanup(lambda: (app.kill(), app.wait()))
        return app, worker

    def test_se_cierra_si_se_cierra_la_aplicacion(self):
        app, worker = self.launch("str(os.getpid())")
        time.sleep(1.5)
        self.assertTrue(alive(worker), "se ha cerrado con la aplicacion abierta")
        app.kill()  # de golpe: no le da tiempo a avisar
        app.wait()
        limit = time.time() + 5
        while alive(worker) and time.time() < limit:
            time.sleep(0.1)
        self.assertFalse(alive(worker), "sigue trabajando sin la aplicacion")

    def test_con_otro_numero_de_proceso_no_se_cierra(self):
        app, worker = self.launch("'1'")  # no es quien lo ha lanzado
        app.kill()
        app.wait()
        time.sleep(2.5)
        self.assertTrue(alive(worker))


if __name__ == "__main__":
    unittest.main()
