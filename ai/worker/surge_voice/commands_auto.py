"""Ordenes "auto" y "clean" del trabajador (RICJURAM STUDIOS).

Capa fina entre la voz automatica (surge_voice/autovoice.py) y lo que el trabajador
ya sabia hacer. No reescribe nada: para entrenar y exportar llama a cmd_train y
cmd_export tal cual y escucha sus eventos; para separar usa stems.separate; para
el dataset usa las funciones de dataset.py, y si algun dia cambian de forma, la
orden cmd_dataset completa.

Se conecta con una linea en voice_worker.py, despues de COMMANDS:
    commands_auto.register(sys.modules[__name__])

No importa numpy ni torch hasta que hace falta: asi se puede limitar antes el
numero de hilos.
"""
import contextlib
import errno
import gc
import inspect
import json
import os
import sys
import threading
import time

FEATURE_BATCH = 8  # frases que se analizan entre dos apuntes en auto.json: es lo mas que se repite al reanudar


class _Link:
    """Mientras dura, los eventos que emite el trabajador llegan aqui en vez de salir por la salida estandar."""

    def __init__(self, worker, on_event):
        self.worker, self.on_event, self.result = worker, on_event, None

    def __enter__(self):
        self.old = self.worker.emit

        def emit(**kw):
            if kw.get("event") == "result":
                self.result = {k: v for k, v in kw.items() if k != "event"}
            else:
                self.on_event(kw)

        self.worker.emit = emit
        return self

    def __exit__(self, *a):
        self.worker.emit = self.old


class _Separator:
    def __init__(self, tools, progress):
        self.tools, self.progress = tools, progress

    def separate(self, x, sr):
        return self.tools.separate(x, sr, self.progress)


class _BestSeparator(_Separator):
    """El bueno: ademas de la voz, sabe dejar solo la principal (clean.can_dry)."""

    def separate(self, x, sr):
        voc = self.tools.roformer("voz", x, sr, self._half(0.0))
        return {"vocals": voc if len(x) == 2 else voc.mean(axis=0, keepdims=True), "other": x - (voc if len(x) == 2 else voc.mean(axis=0, keepdims=True))}

    def dry(self, x, sr):
        # Se deja una decima parte de lo que quita (20 dB menos): no se oye, y tapa los agujeros de silencio digital que la red hace en
        # los agudos. Medido con canciones de voz conocida: error 1,57 dB en vez de 1,63 (y 2,91 con el separador ligero).
        y = self.tools.roformer("seca", x, sr, self._half(0.5))
        return y + 0.1 * (x - y)

    def _half(self, start):  # son dos pasadas y una sola barra
        return (lambda v: self.progress(start + 0.5 * v)) if self.progress else None


class WorkerTools:
    """Lo que la voz automatica necesita: modelos, medidas de tiempo, dataset, entrenar y exportar."""

    def __init__(self, worker, req):
        self.w, self.req = worker, req
        self.base = req.get("base_dir") or ""
        self.stems_dir = req.get("stems_dir") or req.get("model_dir") or ""
        self.config = req.get("config")
        self.sr_name = str(req.get("sample_rate") or "40k")
        self.natural = req.get("mode", "natural") != "classic"  # el mismo ajuste que ya entienden dataset y train
        self._device = self._batch = self._model = None
        self._no_room = {}  # lo que no ha cabido en la tarjeta y cuando: se vuelve a intentar al rato, por si ya hay sitio
        self._best = self._stems_ok = self._vram = None  # se miran cuando hacen falta: antes no se puede importar torch
        self._nets = {}
        self._out = worker.emit  # la salida de verdad: dentro de _Link, worker.emit es otra cosa
        self._lock = threading.Lock()

    # ---------------------------------------------------------- eventos
    def emit(self, **ev):
        with self._lock:
            self._out(**ev)

    def log(self, text):
        """Detalle tecnico para el registro de la app (una linea que no es JSON no se ensena)."""
        with self._lock:
            print("auto: " + text.replace("\n", " ")[:500], file=sys.stderr, flush=True)

    def quit(self, ev):
        """Salida inmediata desde el hilo que vigila la cancelacion, aunque haya un calculo largo a medias."""
        end = threading.Timer(1.0, os._exit, (0,))  # si nadie lee la salida, escribir se quedaria esperando
        end.daemon = True
        end.start()
        if self._lock.acquire(timeout=0.5):
            try:
                sys.stdout.write(json.dumps(ev) + "\n")
                sys.stdout.flush()
            except (OSError, ValueError):
                pass
        os._exit(0)

    # ------------------------------------------------------- dispositivo
    @property
    def device(self):
        if self._device is None:
            self._device = self.w.pick_device(self.req.get("device", "auto"))
            self.w.apply_gpu_limits(self.req, self._device)
        return self._device

    def signature(self):
        import torch

        return "%s, torch %s, %d hilos" % (self.device, torch.__version__, torch.get_num_threads())

    def default_batch(self):
        if self._batch is None:
            # Nunca mas de 4, aunque la tarjeta pueda: las vueltas son las mismas, asi que con un lote de 16 se darian la cuarta
            # parte de los pasos y la voz se quedaria a medio aprender justo en los ordenadores buenos.
            info = self.w.gpu_info() if self.device == "cuda" else {}
            self._batch = min(4, info.get("recommended_batch") or 4)
        return self._batch

    def _try_gpu(self, run, what=None):
        """Sin memoria en la GPU: un unico reintento en la CPU, avisando. 'what': para que en el minuto siguiente vaya directo."""
        if time.monotonic() - self._no_room.get(what, -1e9) < 60.0:
            return run("cpu")
        try:
            return run(self.device)
        except Exception as e:  # noqa: BLE001
            if self.device != "cuda" or not self.w.is_oom(e):
                raise
            import torch

            told = what in self._no_room
            if what:
                self._no_room[what] = time.monotonic()
            self.release()
            torch.cuda.empty_cache()
            if not told:
                self.emit(event="notice", message="La tarjeta gráfica se quedó sin memoria: este paso se hace con el procesador, más despacio. Si la está usando otro programa, ciérralo.")
            return run("cpu")

    def release(self):
        """Suelta el modelo de separacion: el entrenamiento necesita esa memoria."""
        self._model = None
        self._nets = {}
        gc.collect()

    # ------------------------------------------------------------ modelos
    @property
    def best(self):
        if self._best is None:
            self._best = self._wants_best()
        return self._best

    def _wants_best(self):
        """Que separador toca: el bueno (dos redes, casi 2 GB) o el ligero (HTDemucs, 80 MB). Lo elige la persona; si no ha dicho nada, el
        bueno cuando ya esta puesto o hay tarjeta. Con el procesador tarda bastante mas, y eso lo decide quien espera."""
        from . import roformer

        said = str(self.req.get("separator") or "")
        if said in ("best", "light") or not self.stems_dir:
            return said == "best"
        if all(roformer.ready(self.stems_dir, n) for n in roformer.MODELS):
            return True
        s, path = self._spec()
        return not (os.path.isfile(path) and os.path.getsize(path) == s["size"]) and self.device == "cuda"

    def separator_name(self):
        """Lo limpiado con uno no vale para el otro: va apuntado con cada audio."""
        return "roformer" if self.best else "htdemucs"

    def check_ready(self):
        if not self.base or not self.w.base_status(self.base)["ready"]:
            raise ValueError("Falta el motor de voz. Instálalo en Voice Lab y vuelve a intentarlo.")
        if self.sr_name not in self.w.PRETRAINED and not self.config:
            raise ValueError("La frecuencia «%s» no se admite. Usa 32k, 40k o 48k." % self.sr_name)

    def _spec(self):
        from .stems import MODELS

        s = MODELS["htdemucs"]
        return s, os.path.join(self.stems_dir, s["file"])

    def stems_ready(self):
        if not self.stems_dir:
            return False
        if self.best:
            from . import roformer

            return all(roformer.ready(self.stems_dir, n) for n in roformer.MODELS)
        s, path = self._spec()
        return os.path.isfile(path) and os.path.getsize(path) == s["size"]

    def _stems_bytes(self):
        if not self.best:
            return self._spec()[0]["size"]
        from . import roformer

        return sum(m["size"] for n, m in roformer.MODELS.items() if not self.stems_dir or not roformer.ready(self.stems_dir, n))

    def stems_mb(self):
        return self._stems_bytes() >> 20

    def stems_notice(self):
        if self.best:
            return ("Para sacar la voz de tus canciones hay que bajar una sola vez %s GB de la página de sus autores (Hugging Face): lo que separa la voz "
                    "(licencia MIT) y lo que le quita la reverb y los dobles (GPL-3.0). Tu audio no sale de este ordenador." % ("%.1f" % (self._stems_bytes() / 1e9)).replace(".", ","))
        return ("Para quitar la música de tus canciones hay que bajar una sola vez lo que separa la voz (HTDemucs, unos %d MB, de su servidor "
                "oficial). Tu audio no sale de este ordenador. Su código es libre (MIT); su autor avisa de que la licencia del modelo no está "
                "clara del todo." % self.stems_mb())

    def allow_stems(self):
        self._stems_ok = bool(self.stems_dir)

    def can_separate(self):
        if self._stems_ok is None:
            self._stems_ok = self.stems_ready()
        return self._stems_ok

    def _pretrained_missing(self):
        """Tamano de cada modelo de partida que falta (con 'config', un modelo de prueba, no hacen falta)."""
        if self.config:
            return []
        d, out = os.path.join(self.base, "pretrained_v2"), []
        for fname, _sha, size in self.w.PRETRAINED[self.sr_name].values():
            p = os.path.join(d, fname)
            if not (os.path.isfile(p) and os.path.getsize(p) == size):
                out.append(size)
        return out

    def download_bytes(self, stems=True):
        return sum(self._pretrained_missing()) + (0 if not stems or not self.stems_dir or self.stems_ready() else self._stems_bytes() * (1.6 if self.best else 1.0))

    def fetch(self, say, with_stems):
        """Baja lo que falte antes de empezar: mejor fallar en el primer minuto que tras horas de limpieza."""

        def on(ev):
            if ev.get("event") == "progress":
                say(ev["stage"] + ".", ev["value"])

        try:
            if with_stems and not self.stems_ready() and self.best:
                self._fetch_best(say)
            elif with_stems and not self.stems_ready():
                s, path = self._spec()
                os.makedirs(self.stems_dir, exist_ok=True)
                with _Link(self.w, on):
                    self.w.download(s["url"], path, s["size"], s["sha256"], "el modelo que separa la voz", 0.0, 0.3)
            if self._pretrained_missing():
                with _Link(self.w, on):
                    self.w.ensure_pretrained(self.base, self.sr_name)
        except OSError as e:
            raise ValueError("No se pudo descargar lo que falta para entrenar. Revisa la conexión a internet y vuelve a intentarlo.") from e

    def _fetch_best(self, say):
        from . import roformer
        from .autobase import UserError
        from .commands_sing import fetch

        missing = [n for n in roformer.MODELS if not roformer.ready(self.stems_dir, n)]
        for i, n in enumerate(missing):
            m, orig = roformer.MODELS[n], os.path.join(self.stems_dir, n + ".descarga")

            def told(have, why="", i=i, m=m):
                v = 0.3 * (i + 0.95 * have / m["size"]) / len(missing)
                say(why + "." if why else "Descargando %s (%d de %d MB)." % (m["label"], have >> 20, m["size"] >> 20), v)

            if not (os.path.isfile(orig) and os.path.getsize(orig) == m["size"]):
                fetch(m["url"], orig, m["size"], m["sha256"], told, m["label"])
            say("Preparando %s." % m["label"], 0.3 * (i + 0.97) / len(missing))
            try:
                roformer.prepare(orig, self.stems_dir, n)
            except OSError as e:  # lo descargado esta bien y se queda: no hay que bajarlo otra vez
                if e.errno == errno.ENOSPC:
                    raise UserError("No queda sitio en el disco para %s. Libera 1 GB y dale a seguir: lo descargado no se pierde." % m["label"]) from e
                raise UserError("No se ha podido guardar %s: otro programa no deja. Dale a seguir en un momento: lo descargado no se pierde." % m["label"]) from e
            except ValueError:
                with contextlib.suppress(OSError):
                    os.remove(orig)
                raise
            with contextlib.suppress(OSError):
                os.remove(orig)

    # ------------------------------------------------------------ separar
    def separator(self, progress=None):
        return (_BestSeparator if self.best else _Separator)(self, progress) if self.can_separate() else None

    def _load_net(self, name):
        from . import roformer
        from .autobase import EngineError, no_memory

        if name not in self._nets:
            try:
                self._nets[name] = roformer.load(self.stems_dir, name)
            except Exception as e:  # noqa: BLE001
                if no_memory(e):  # el archivo esta bien
                    raise
                if isinstance(e, OSError) and not isinstance(e, FileNotFoundError):
                    raise EngineError("No se puede abrir %s: otro programa lo tiene cogido. Dale a seguir en un momento." % roformer.MODELS[name]["label"]) from e
                with contextlib.suppress(OSError):  # la proxima vez se vuelve a bajar
                    os.remove(roformer.path_of(self.stems_dir, name))
                raise EngineError("No se puede abrir %s. Vuelve a empezar para descargarlo otra vez." % roformer.MODELS[name]["label"]) from e
        return self._nets[name]

    def roformer(self, name, x, sr, progress=None):
        """Una de las dos redes. En una tarjeta con poca memoria solo esta la que se usa."""
        from . import roformer

        net = self._load_net(name)
        y = self._try_gpu(lambda dev: roformer.separate(net, x, sr, device=dev, progress=progress), "roformer")
        if self.device == "cuda":
            if self._vram is None:
                self._vram = self.w.gpu_info().get("vram_total_mb") or 0
            if self._vram < 6000:
                net.to("cpu")
        return y

    def _load_stems(self):
        from . import stems
        from .autobase import EngineError

        if self._model is None:
            s, path = self._spec()
            try:
                self._model = stems.load_model(path, s["sha256"])
            except Exception as e:  # noqa: BLE001
                raise EngineError("No se puede abrir el modelo que separa la voz. Borra «%s» y vuelve a empezar para descargarlo otra vez." % path) from e
        return self._model

    def separate(self, x, sr, progress=None):
        from . import stems

        return self._try_gpu(lambda dev: stems.separate(self._load_stems(), x, sr, device=dev, progress=progress))

    # ------------------------------------------------------- cronometrar
    def _timed(self, run):
        """La mejor de dos pasadas: en la GPU la primera incluye preparativos, y una suelta puede pillar al ordenador
        ocupado con otra cosa y anunciar varias veces mas de lo que luego tarda."""
        times = []
        for _ in range(2):
            t = time.monotonic()
            run()
            times.append(time.monotonic() - t)
        return min(times)

    def time_separation(self):
        """Segundos por tramo de HTDemucs (cada tramo adelanta 5,85 s de audio)."""
        import numpy as np

        x = np.random.RandomState(1).standard_normal((2, 4 * 44100)).astype(np.float32) * 0.05
        if self.best:  # dos redes, y cada trozo suyo adelanta 6 s
            for n in ("voz", "seca"):
                self._load_net(n)
            return self._timed(lambda: (self.roformer("voz", x, 44100), self.roformer("seca", x, 44100))) * 5.85 / 6.0
        self._load_stems()  # cargar el modelo no cuenta como separar
        return self._timed(lambda: self.separate(x, 44100))

    def time_features(self):
        """(segundos que tarda en cargar HuBERT y RMVPE, segundos de analisis por segundo de audio)."""
        import shutil
        import tempfile

        import numpy as np

        from . import dataset as dsm
        from .audio_io import write_wav_float

        t = time.monotonic()
        hub, rm = self.w._load_base(self.base, self.device)
        load = time.monotonic() - t
        n = np.arange(4 * 16000) / 16000
        x = (0.2 * np.sin(2 * np.pi * 180 * n) + 0.01 * np.random.RandomState(1).standard_normal(len(n))).astype(np.float32)
        # Se cronometra la misma funcion que se usara luego. La carpeta es siempre la misma: si se cancela aqui, no se acumulan.
        d = os.path.join(self.req.get("run_dir") or tempfile.gettempdir(), "auto", "medida")
        os.makedirs(os.path.join(d, "1_16k"), exist_ok=True)
        try:
            write_wav_float(os.path.join(d, "1_16k", "x.wav"), x, 16000)
            sec = self._timed(lambda: dsm.extract_features(d, ["x"], hub, rm, self.device, natural=self.natural)) / 4.0
        finally:
            shutil.rmtree(d, ignore_errors=True)
        del hub, rm
        gc.collect()
        return load, sec

    def time_training(self, batch, sr_name):
        try:
            return self._time_training(batch, sr_name)
        except Exception as e:  # noqa: BLE001
            if self.device != "cuda" or not self.w.is_oom(e):
                raise
            failed = str(e)
        self.log("no cabe en la tarjeta: %s" % failed)
        gc.collect()
        from . import trainer

        trainer.free_memory()
        self._device = self.req["device"] = "cpu"
        if self.req.get("precision") == "fp16":  # solo la admiten las tarjetas: sin esto, seguir fallaba cada vez
            self.req["precision"] = "fp32"
        self.emit(event="notice", message="Tu tarjeta gráfica no tiene memoria para entrenar una voz: se usa el procesador, que tarda bastante más.")
        return self._time_training(batch, sr_name)

    def _time_training(self, batch, sr_name):
        """Pasos de verdad con el modelo y el lote que se van a usar (datos al azar). El primero no cuenta: incluye
        preparativos. Con dos basta si son lentos; si son rapidos se hacen unos pocos mas, porque uno suelto engana.
        Y una conversion, que es lo que el entrenador repite al final de cada vuelta con las frases reservadas."""
        import torch

        from . import trainer
        from .train_model import CONFIGS, MultiPeriodDiscriminator, TrainSynth

        self.release()
        cfg, dev, t0 = self.config or CONFIGS[sr_name], self.device, time.monotonic()
        hop = cfg["hop"]
        G = TrainSynth(cfg["model"], cfg["segment"] // hop).to(dev)
        G.dec.clean = trainer.RECIPE["clean"]
        D = MultiPeriodDiscriminator().to(dev)
        optG = torch.optim.AdamW(G.parameters(), trainer.LR, betas=trainer.BETAS, eps=trainer.EPS)
        optD = torch.optim.AdamW(D.parameters(), trainer.LR, betas=trainer.BETAS, eps=trainer.EPS)
        amp = trainer.Amp(dev, self.req.get("precision", "fp32"))
        load = time.monotonic() - t0
        n = max(cfg["segment"] // hop + 2, int(3.7 * cfg["sr"] / hop))
        g = torch.Generator().manual_seed(1)
        data = [torch.randn(batch, n, 768, generator=g), torch.randint(1, 255, (batch, n), generator=g), torch.full((batch, n), 180.0),
                torch.randn(batch, n * hop, generator=g) * 0.05, torch.full((batch,), n, dtype=torch.long)]
        data = [x.to(dev) for x in data]
        accum, times = max(1, int(self.req.get("accum", 1))), []
        while len(times) < 2 or (sum(times[1:]) < 1.5 and len(times) < 6):
            t = time.monotonic()
            try:
                trainer.train_step(G, D, optG, optD, cfg, data, accum=accum, amp=amp, state={})
            except Exception as e:  # noqa: BLE001 - el entrenador tambien parte el lote si no cabe
                if not self.w.is_oom(e) or accum >= batch:
                    raise
                trainer.free_memory()
                accum = min(batch, accum * 2)
                continue
            times.append(time.monotonic() - t)
        G.eval()
        t = time.monotonic()
        G.convert(data[0], data[4], data[1], data[2], torch.zeros(batch, dtype=torch.long, device=dev)).cpu()
        piece = (time.monotonic() - t) / batch
        del G, D, optG, optD, data
        gc.collect()
        trainer.free_memory()
        # Una frase de cada 20 se reserva y se sintetiza dos veces por vuelta; aparte, la muestra para oir (unas 3 frases).
        return {"step": sorted(times[1:])[(len(times) - 1) // 2], "train_load": load + 2.0 + 5 * piece, "epoch_extra": 0.3 + 3 * piece, "epoch_piece": piece / 10.0}

    def checkpoint_bytes(self, run_dir):
        """Lo que falta por ocupar: el punto de control, la copia que se escribe antes de cambiarlo y la mejor voz."""
        ck = os.path.join(run_dir, "checkpoints", "latest.pt")
        have = os.path.getsize(ck) if os.path.isfile(ck) else 0
        return max(0, (100e6 if self.config else 2 * 1.46e9 + 0.12e9) - have)

    # ------------------------------------------------------------ dataset
    def make_dataset(self, files, sr_name, out, ds, save, step, stop):
        """Prepara el dataset y se puede parar entre frases. 'ds' es la parte de auto.json donde se apunta."""
        from . import dataset as dsm
        from .autobase import Paused, UserError
        from .train_model import CONFIGS

        self.release()
        if not dataset_fits(dsm):
            return self._whole_dataset(files, sr_name, step)
        try:
            if not ds.get("ids"):
                sr = self.config["sr"] if self.config else CONFIGS[sr_name]["sr"]
                ids, rep = dsm.prepare_audio(files, sr, out, lambda v: step(0.08 * v, "Cortando las frases."), stop.paused)
                if not ids:
                    raise UserError("Después de cortar no queda voz que sirva. Añade más audios.")
                quiet = dsm.add_silence(out, dsm.split_ids(ids)[0], sr) if self.natural else []
                ds.update(ids=ids, quiet=quiet, report=rep, featured=0)
                save()
            rep, ids = ds["report"], ds["ids"] + ds["quiet"]
            if ds["featured"] < len(ids):
                step(0.08 + 0.92 * ds["featured"] / len(ids), "Analizando la voz elegida.")
                hub, rm = self.w._load_base(self.base, self.device)
                calls = [0]

                def tick(_stage, _v):  # dos avisos por frase: tono y contenido
                    calls[0] += 1
                    step(0.08 + 0.92 * min(1.0, (ds["featured"] + min(calls[0] / 2.0, FEATURE_BATCH)) / len(ids)))

                while ds["featured"] < len(ids):
                    stop.check()
                    calls[0] = 0
                    part = ids[ds["featured"] : ds["featured"] + FEATURE_BATCH]
                    dsm.extract_features(out, part, hub, rm, self.device, tick, stop.paused, self.natural)
                    ds["featured"] += len(part)
                    save()
                del hub, rm
                gc.collect()
        except KeyboardInterrupt:  # asi avisa dataset.py de que se ha pedido parar
            raise Paused() from None
        train, val = dsm.split_ids(ds["ids"])
        rep.update(train_pieces=len(train), val_pieces=len(val), silence_pieces=len(ds["quiet"]), range=dsm.voice_range(out, ds["ids"]))
        dsm.write_filelist(out, sr_name, train + ds["quiet"], val, rep)
        return rep

    def _whole_dataset(self, files, sr_name, step):
        """dataset.py ya no tiene la forma que se esperaba: se usa la orden entera (sin pausa a mitad)."""
        r = {"run_dir": self.req["run_dir"], "inputs": files, "sample_rate": sr_name, "base_dir": self.base, "device": self.req.get("device", "auto"),
             "mode": self.req.get("mode", "natural")}
        with _Link(self.w, lambda ev: step(ev["value"]) if ev.get("event") == "progress" else None) as link:
            self.w.cmd_dataset(r)
        return link.result

    # ------------------------------------------------- entrenar y exportar
    def train(self, req, on_event):
        self.release()
        r = {"base_dir": self.base}
        for k in ("device", "precision", "threads", "vram_fraction", "accum", "config", "mode", "patience", "min_epochs"):
            if self.req.get(k) is not None:
                r[k] = self.req[k]
        r.update(req)
        with _Link(self.w, on_event) as link:
            self.w.cmd_train(r)
        return (link.result or {}).get("status", "done")

    def export(self, req, on_event):
        with _Link(self.w, on_event) as link:
            self.w.cmd_export(req)
        return link.result


def dataset_fits(dsm):
    """Comprueba que dataset.py se sigue llamando igual (lo mira tambien una prueba automatica)."""
    want = {"prepare_audio": ("inputs", "sr", "out_dir", "progress", "cancelled"),
            "extract_features": ("out_dir", "ids", "hubert", "rmvpe", "device", "progress", "cancelled", "natural"),
            "split_ids": ("ids",), "add_silence": ("out_dir", "train", "sr"), "voice_range": ("out_dir", "ids"),
            "write_filelist": ("out_dir", "sr_name", "train", "val", "report")}
    for name, args in want.items():
        f = getattr(dsm, name, None)
        if f is None:
            return False
        ps = list(inspect.signature(f).parameters.values())
        extra = [p for p in ps[len(args) :] if p.default is p.empty and p.kind in (p.POSITIONAL_OR_KEYWORD, p.KEYWORD_ONLY)]
        if tuple(p.name for p in ps[: len(args)]) != args or extra:
            return False
    return True


def _start(req):
    """Numero de hilos, antes de cargar numpy: despues ya no hace caso.

    numpy va siempre con uno. La limpieza multiplica miles de matrices pequenas y repartirlas entre hilos es peor: con
    dos y el ordenador ocupado, quitar el eco tardaba hasta 20 veces mas. PyTorch, que es quien hace el trabajo gordo,
    usa los suyos."""
    n = int(req.get("threads", 0) or 0)
    os.environ["OPENBLAS_NUM_THREADS"] = "1"
    if n > 0:
        for k in ("OMP_NUM_THREADS", "MKL_NUM_THREADS"):
            os.environ[k] = str(n)
    import torch

    torch.set_num_threads(n or max(1, min(8, os.cpu_count() or 1)))


def cmd_auto(worker, req):
    """De una lista de audios a una voz entrenada. Peticion, eventos y resultados: LEEME.md de la pieza."""
    _start(req)
    from .autovoice import AutoVoice

    tools = WorkerTools(worker, req)
    out = AutoVoice(req, tools).run()
    tools.emit(event="result", **out)


def cmd_clean(worker, req):
    """Limpia un audio suelto: {"input", "output", "music", "noise", "echo", "stems_dir", "consent", "cancel_file"}."""
    _start(req)
    from .autobase import Stop, check_consent
    from .autovoice import clean_file

    check_consent(req.get("consent"))
    tools, half, leaving = WorkerTools(worker, req), [], threading.Event()

    def cancelled():
        leaving.set()
        for w in half:  # no se deja un archivo a medias (en Windows hay que cerrarlo antes de borrarlo)
            with contextlib.suppress(Exception):
                w.close()
            with contextlib.suppress(OSError):
                os.remove(w.path)
        tools.quit({"event": "result", "status": "cancelled", "message": "Cancelado."})

    stop = Stop("", req.get("cancel_file"), cancelled)
    try:
        out = clean_file(req.get("input"), req.get("output"), tools, req.get("music"), req.get("noise"), req.get("echo"), lambda v, m: worker.progress(m, v), half.append)
    except Exception:
        if leaving.is_set():
            time.sleep(5)  # ha fallado porque el otro hilo esta cerrando el programa: que termine el
        raise
    finally:
        stop.close()
    tools.emit(event="result", status="done", **out)


def register(worker):
    worker.COMMANDS["auto"] = lambda req: cmd_auto(worker, req)
    worker.COMMANDS["clean"] = lambda req: cmd_clean(worker, req)
