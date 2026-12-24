"""Pruebas de la ruta GPU de Voice Lab (1.1) que se pueden ejecutar sin GPU.

Comprueban la precision mixta (bf16 en CPU), la acumulacion de gradientes, la recuperacion ante falta de
memoria (simulada), la eleccion de dispositivo y el comando "hw". La validacion con una GPU NVIDIA real
NO se hace aqui: queda pendiente (ver docs/WINDOWS_TEST_PLAN.md).
"""
import hashlib
import os
import sys
import tempfile
import unittest

import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))

from test_train import TINY, fake_dataset, run_worker, tiny_req  # noqa: E402

from surge_voice import train_model, trainer  # noqa: E402
import voice_worker  # noqa: E402


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def oom_error():
    cls = getattr(torch, "OutOfMemoryError", None) or torch.cuda.OutOfMemoryError
    return cls("CUDA out of memory (simulado)")


class AmpTest(unittest.TestCase):
    def test_precisions(self):
        self.assertIsNone(trainer.Amp("cpu", "fp32").dtype)
        self.assertEqual(trainer.Amp("cpu", "bf16").dtype, torch.bfloat16)
        self.assertIsNone(trainer.Amp("cpu", "auto").dtype)  # en CPU, auto = fp32
        with self.assertRaises(ValueError):
            trainer.Amp("cpu", "fp16")  # fp16 solo en GPU
        with self.assertRaises(ValueError):
            trainer.Amp("cpu", "fp8")


class AccumTest(unittest.TestCase):
    def _setup(self):
        torch.manual_seed(3)
        G = train_model.TrainSynth(TINY["model"], TINY["segment"] // TINY["hop"])
        D = train_model.MultiPeriodDiscriminator()
        return G, D

    def test_precision_de_cada_tarjeta(self):
        """bf16 solo donde es de verdad: en una RTX 20 PyTorch lo imita y va mucho mas lento. Las GTX 16, fp32: con fp16 dan NaN."""
        for name, major, want in (("NVIDIA GeForce RTX 5070 Ti", 12, "bf16"), ("NVIDIA GeForce RTX 4060 Laptop GPU", 8, "bf16"), ("NVIDIA GeForce RTX 3050", 8, "bf16"),
                                  ("NVIDIA GeForce RTX 2060 SUPER", 7, "fp16"), ("NVIDIA TITAN RTX", 7, "fp16"), ("Tesla T4", 7, "fp16"),
                                  ("NVIDIA GeForce GTX 1660 Ti", 7, "fp32"), ("NVIDIA GeForce GTX 1650", 7, "fp32"), ("NVIDIA T400 4GB", 7, "fp32")):
            self.assertEqual(trainer.card_precision(name, major), want, name)

    def test_rng_replay_gives_same_forward(self):
        """La fase 2 (generador) recalcula cada trozo con el mismo estado aleatorio que la fase 1."""
        with tempfile.TemporaryDirectory() as d:
            ids = fake_dataset(d, n_items=4)
            data = trainer.Data(os.path.join(d, "dataset"), TINY["hop"])
            batch = data.batch(ids[:3], "cpu")
            G, _D = self._setup()
            amp = trainer.Amp("cpu")
            st = trainer._rng_get("cpu")
            o1 = trainer._g_forward(G, TINY, *batch, amp)[0]
            trainer._rng_set(st, "cpu")
            o2 = trainer._g_forward(G, TINY, *batch, amp)[0]
            self.assertTrue(torch.equal(o1, o2))

    def test_chunked_discriminator_gradient_equals_full_batch(self):
        """La ponderacion por trozos da el mismo gradiente del discriminador que el lote entero."""
        torch.manual_seed(5)
        D = train_model.MultiPeriodDiscriminator()
        amp = trainer.Amp("cpu")
        w = torch.randn(4, 1, TINY["segment"]) * 0.3
        o = torch.randn(4, 1, TINY["segment"]) * 0.3
        D.zero_grad()
        trainer._d_loss(D, w, o, amp).backward()
        full = [p.grad.clone() for p in D.parameters()]
        D.zero_grad()
        for c in ([0, 1], [2, 3]):
            (trainer._d_loss(D, w[c], o[c], amp) * 0.5).backward()
        for a, b in zip(full, (p.grad for p in D.parameters())):
            self.assertTrue(torch.allclose(a, b, atol=1e-5, rtol=1e-4))

    def test_train_with_accum_and_bf16_runs_and_resumes(self):
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            req = tiny_req(d, epochs=1, accum=2, precision="bf16")
            self.assertEqual(trainer.run(req, lambda *a: None, lambda e: None), "done")
            ck = torch.load(os.path.join(d, "checkpoints", trainer.CKPT), map_location="cpu", weights_only=True)
            self.assertEqual(ck["state"]["accum"], 2)
            self.assertEqual(ck["precision"], "bf16")
            hist = ck["state"]["history"]
            self.assertEqual(len(hist), 1)
            for k in trainer.LOSS_KEYS:
                self.assertTrue(hist[0][k] == hist[0][k])  # no NaN
            # Reanudar una epoca mas
            req2 = tiny_req(d, epochs=2, accum=1, precision="bf16", resume=True)
            self.assertEqual(trainer.run(req2, lambda *a: None, lambda e: None), "done")
            ck2 = torch.load(os.path.join(d, "checkpoints", trainer.CKPT), map_location="cpu", weights_only=True)
            self.assertEqual(len(ck2["state"]["history"]), 2)
            self.assertEqual(ck2["state"]["accum"], 2)  # se mantiene el reparto que funciono

    def test_old_checkpoint_without_accum_resumes(self):
        """Un punto de control de la 1.0 (sin 'accum' ni 'amp') se reanuda."""
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            self.assertEqual(trainer.run(tiny_req(d, epochs=1), lambda *a: None, lambda e: None), "done")
            p = os.path.join(d, "checkpoints", trainer.CKPT)
            ck = torch.load(p, map_location="cpu", weights_only=True)
            ck["state"].pop("accum", None)
            ck.pop("amp", None)
            ck.pop("precision", None)
            torch.save(ck, p)
            self.assertEqual(trainer.run(tiny_req(d, epochs=2, resume=True), lambda *a: None, lambda e: None), "done")


class OomRecoveryTest(unittest.TestCase):
    def test_oom_splits_batch_and_continues(self):
        real = trainer.train_step
        calls = {"n": 0}

        def flaky(G, D, optG, optD, cfg, batch, accum=1, amp=None, state=None):
            calls["n"] += 1
            if accum < 2:
                raise oom_error()
            return real(G, D, optG, optD, cfg, batch, accum, amp, state)

        notices = []
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            trainer.train_step = flaky
            try:
                st = trainer.run(tiny_req(d, epochs=1, on_notice=notices.append), lambda *a: None, lambda e: None)
            finally:
                trainer.train_step = real
            self.assertEqual(st, "done")
            self.assertEqual(len(notices), 1)
            self.assertIn("2 trozos", notices[0])
            ck = torch.load(os.path.join(d, "checkpoints", trainer.CKPT), map_location="cpu", weights_only=True)
            self.assertEqual(ck["state"]["accum"], 2)

    def test_oom_retries_are_bounded_and_checkpoint_kept(self):
        real = trainer.train_step

        def always(*a, **k):
            raise oom_error()

        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            self.assertEqual(trainer.run(tiny_req(d, epochs=1), lambda *a: None, lambda e: None), "done")
            p = os.path.join(d, "checkpoints", trainer.CKPT)
            before = sha(p)
            notices = []
            trainer.train_step = always
            try:
                with self.assertRaises(MemoryError):
                    trainer.run(tiny_req(d, epochs=2, resume=True, max_oom_retries=3, on_notice=notices.append),
                                lambda *a: None, lambda e: None)
            finally:
                trainer.train_step = real
            self.assertLessEqual(len(notices), 3)
            self.assertEqual(sha(p), before)  # el punto de control no se toca

    def test_other_errors_are_not_retried(self):
        real = trainer.train_step
        calls = {"n": 0}

        def bad(*a, **k):
            calls["n"] += 1
            raise RuntimeError("otro fallo")

        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            trainer.train_step = bad
            try:
                with self.assertRaises(RuntimeError):
                    trainer.run(tiny_req(d, epochs=1), lambda *a: None, lambda e: None)
            finally:
                trainer.train_step = real
            self.assertEqual(calls["n"], 1)


class DeviceTest(unittest.TestCase):
    def test_cuda_arch_supported(self):
        # Lista real del PyTorch 2.16.0+cu132.
        flags = ["sm_75", "sm_80", "sm_86", "sm_90", "sm_100", "sm_120"]
        sup = voice_worker.cuda_arch_supported
        self.assertTrue(sup(7, 5, flags))    # RTX 20 / GTX 16
        self.assertTrue(sup(8, 6, flags))    # RTX 30
        self.assertTrue(sup(8, 9, flags))    # RTX 40 (cubin sm_86 vale para 8.9)
        self.assertTrue(sup(12, 0, flags))   # RTX 50
        self.assertFalse(sup(6, 1, flags))   # GTX 10: demasiado antigua para CUDA 13
        self.assertFalse(sup(7, 0, flags))   # Volta
        self.assertFalse(sup(13, 0, flags))  # generacion futura sin PTX
        self.assertTrue(sup(13, 0, flags + ["compute_120"]))  # con PTX, si
        self.assertEqual(voice_worker._min_capability(flags), "7.5")

    def test_recommend_batch(self):
        self.assertEqual(voice_worker.recommend_batch(0), 4)
        self.assertEqual(voice_worker.recommend_batch(3000), 2)
        self.assertEqual(voice_worker.recommend_batch(6000), 4)
        self.assertEqual(voice_worker.recommend_batch(8000), 6)
        self.assertEqual(voice_worker.recommend_batch(11000), 8)
        self.assertEqual(voice_worker.recommend_batch(16000), 12)
        self.assertEqual(voice_worker.recommend_batch(24000), 16)

    @unittest.skipIf(torch.cuda.is_available(), "hay GPU: esta prueba es para equipos sin GPU")
    def test_cuda_request_without_gpu_is_a_clear_error(self):
        with self.assertRaises(ValueError) as cm:
            voice_worker.pick_device("cuda")
        self.assertIn("GPU", str(cm.exception))
        self.assertEqual(voice_worker.pick_device("auto"), "cpu")
        self.assertEqual(voice_worker.pick_device("cpu"), "cpu")

    def test_hw_command(self):
        with tempfile.TemporaryDirectory() as d:
            rc, ev = run_worker("hw", {}, d)
            self.assertEqual(rc, 0)
            r = ev[-1]
            self.assertEqual(r["event"], "result")
            self.assertGreater(r["cpu_threads"], 0)
            g = r["gpu"]
            self.assertEqual(g["available"], torch.cuda.is_available())
            if not g["available"]:
                self.assertNotIn("name", g)  # sin GPU no se inventa ninguna
            else:
                self.assertGreater(g["vram_total_mb"], 0)

    @unittest.skipIf(torch.cuda.is_available(), "hay GPU")
    def test_train_on_cuda_without_gpu_fails_cleanly(self):
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            rc, ev = run_worker("train", {"run_dir": d, "epochs": 1, "batch_size": 2, "device": "cuda",
                                          "config": TINY}, d)
            self.assertEqual(rc, 1)
            self.assertEqual(ev[-1]["event"], "error")
            self.assertIn("GPU", ev[-1]["message"])


@unittest.skipUnless(torch.cuda.is_available(), "sin GPU NVIDIA en este equipo: validacion fisica PENDIENTE")
class RealGpuTest(unittest.TestCase):
    def test_train_fp16_on_gpu(self):
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            self.assertEqual(trainer.run(tiny_req(d, epochs=1, device="cuda", precision="auto"),
                                         lambda *a: None, lambda e: None), "done")


if __name__ == "__main__":
    unittest.main()
