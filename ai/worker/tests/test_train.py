"""Pruebas del entrenamiento de voces (python -m unittest desde ai/worker).

Solo usan audio sintetico y un modelo diminuto. Las pruebas que necesitan
los modelos base (HuBERT y RMVPE) usan SURGE_VOICE_BASE; las que necesitan
los preentrenados de 40k los buscan en SURGE_VOICE_BASE/pretrained_v2. Si
no estan, se omiten y unittest lo dice.
"""
import io
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

import numpy as np
import torch

HERE = os.path.dirname(os.path.abspath(__file__))
WORKER = os.path.dirname(HERE)
sys.path.insert(0, WORKER)

from surge_voice import audio_io, dataset, mel, surgevoice, synth, train_model, trainer  # noqa: E402

BASE = os.environ.get("SURGE_VOICE_BASE", "")
HAS_BASE = bool(BASE) and os.path.isfile(os.path.join(BASE, "rmvpe.pt"))
PRE40 = os.path.join(BASE, "pretrained_v2") if BASE else ""
HAS_PRE40 = bool(PRE40) and os.path.isfile(os.path.join(PRE40, "f0G40k.pth")) and os.path.isfile(os.path.join(PRE40, "f0D40k.pth"))

# Modelo diminuto a 40 kHz (salto 400) para que las pruebas vayan rapido.
TINY = {
    "sr": 40000, "n_fft": 512, "hop": 400, "win": 512, "n_mels": 40, "segment": 6400,
    "model": [257, 16, 16, 16, 32, 2, 2, 3, 0, "1", [3], [[1, 3, 5]], [10, 10, 2, 2], 32, [20, 20, 4, 4], 4, 16, 40000],
}


def voice(seconds, sr, f0=180.0, seed=0, amp=0.4):
    """Voz sintetica: diente de sierra con vibrato y un poco de ruido."""
    rng = np.random.RandomState(seed)
    t = np.arange(int(seconds * sr)) / sr
    f = f0 * (1 + 0.03 * np.sin(2 * np.pi * 5.0 * t))
    ph = 2 * np.pi * np.cumsum(f) / sr
    x = (1 - 2 * ((ph / (2 * np.pi)) % 1.0)) * 0.6 + 0.4 * np.sin(ph)
    return (x * amp + rng.randn(len(t)) * 0.002).astype(np.float32)


def fake_dataset(run_dir, n_items=6, seconds=1.2, sr=40000, n_val=1, seed=0):
    """Dataset con el formato de dataset.py pero con caracteristicas
    sinteticas (sin HuBERT ni RMVPE)."""
    ds = os.path.join(run_dir, "dataset")
    for d in ("0_gt", "1_16k", "2a_f0", "2b_f0nsf", "3_feature768"):
        os.makedirs(os.path.join(ds, d), exist_ok=True)
    rng = np.random.RandomState(seed)
    ids = []
    for i in range(n_items):
        pid = "000_%03d_00" % i
        f0 = 150.0 + 20 * i
        x = dataset.normalize(voice(seconds, sr, f0, seed + i))
        audio_io.write_wav_float(os.path.join(ds, "0_gt", pid + ".wav"), x, sr)
        frames = int(seconds * 100)
        pf = np.full(frames, f0, dtype=np.float32)
        np.save(os.path.join(ds, "2b_f0nsf", pid + ".npy"), pf, allow_pickle=False)
        from surge_voice.pipeline import f0_to_coarse

        np.save(os.path.join(ds, "2a_f0", pid + ".npy"), f0_to_coarse(pf.copy()), allow_pickle=False)
        feats = (rng.randn(frames // 2, 768) * 0.5 + i * 0.1).astype(np.float32)
        np.save(os.path.join(ds, "3_feature768", pid + ".npy"), feats, allow_pickle=False)
        ids.append(pid)
    dataset.write_filelist(ds, "40k", ids[n_val:], ids[:n_val], {"kept_seconds": seconds * n_items})
    return ids


def tiny_req(run_dir, **kw):
    req = {"run_dir": run_dir, "epochs": 2, "batch_size": 2, "save_every": 1, "seed": 7, "device": "cpu", "config": TINY}
    req.update(kw)
    return req


class WeightNormTest(unittest.TestCase):
    def test_names_and_gradients(self):
        torch.manual_seed(0)
        c = torch.nn.Conv1d(3, 4, 5)
        w0 = c.weight.detach().clone()
        train_model.weight_norm(c)
        names = sorted(n for n, _ in c.named_parameters())
        self.assertEqual(names, ["bias", "weight_g", "weight_v"])
        self.assertEqual(tuple(c.weight_g.shape), (4, 1, 1))
        x = torch.randn(2, 3, 20)
        self.assertTrue(torch.allclose(c(x), torch.nn.functional.conv1d(x, w0, c.bias), atol=1e-6))
        c(x).pow(2).sum().backward()
        self.assertIsNotNone(c.weight_g.grad)
        self.assertGreater(float(c.weight_v.grad.abs().sum()), 0)
        # Al cambiar g cambia la salida (el peso se recalcula en cada pasada).
        with torch.no_grad():
            c.weight_g.mul_(2)
        self.assertTrue(torch.allclose(c(x) - c.bias[None, :, None], 2 * (torch.nn.functional.conv1d(x, w0)), atol=1e-5))

    def test_trainsynth_exports_to_inference_model(self):
        torch.manual_seed(1)
        G = train_model.TrainSynth(TINY["model"], TINY["segment"] // TINY["hop"])
        with torch.no_grad():
            for p in G.parameters():
                p.add_(torch.randn_like(p) * 0.02)
        keys = G.state_dict().keys()
        self.assertTrue(any(k.startswith("enc_q.") for k in keys))
        self.assertIn("dec.ups.0.weight_g", keys)
        self.assertNotIn("dec.ups.0.weight", keys)
        w = G.export_weights()
        self.assertFalse(any(k.startswith("enc_q.") for k in w))
        self.assertTrue(all(v.dtype == torch.float16 for v in w.values()))
        m, info = synth.load_rvc_model({"weight": w, "config": TINY["model"], "f0": 1, "version": "v2", "info": ""})
        self.assertEqual(info["version"], "v2")
        # Mismos pesos (en media precision) en el modelo de entrenamiento: misma salida.
        G.load_state_dict({**G.state_dict(), **{k: v.float() for k, v in w.items()}})
        G.eval()
        t = 30
        phone = torch.randn(1, t, 768)
        pitch = torch.full((1, t), 60, dtype=torch.long)
        pitchf = torch.full((1, t), 200.0)
        lens = torch.tensor([t])
        sid = torch.tensor([0])
        torch.manual_seed(5)
        a = m.infer(phone, lens, pitch, pitchf, sid)
        torch.manual_seed(5)
        with torch.no_grad():
            b = G.infer(phone, lens, pitch, pitchf, sid)
        self.assertEqual(a.shape, b.shape)
        self.assertLess(float((a - b).abs().max()), 1e-4)

    def test_flow_forward_inverts_reverse(self):
        torch.manual_seed(2)
        G = train_model.TrainSynth(TINY["model"], 16)
        with torch.no_grad():
            for p in G.flow.parameters():
                p.add_(torch.randn_like(p) * 0.05)
        x = torch.randn(2, 16, 25)
        m = torch.ones(2, 1, 25)
        g = torch.randn(2, 16, 1)
        with torch.no_grad():
            y = G.flow.forward_flow(x, m, g)
            back = G.flow.reverse(y, m, g)
        self.assertGreater(float((y - x).abs().max()), 1e-3)
        self.assertLess(float((back - x).abs().max()), 1e-4)


class MelTest(unittest.TestCase):
    def test_filterbank_matches_librosa(self):
        try:
            import librosa
        except ImportError:
            self.skipTest("librosa no instalado")
        for sr, n_fft, n_mels in ((40000, 2048, 125), (48000, 2048, 128), (32000, 1024, 80)):
            ours = np.asarray(mel.mel_filterbank(sr, n_fft, n_mels))
            ref = librosa.filters.mel(sr=sr, n_fft=n_fft, n_mels=n_mels)
            self.assertLess(float(np.abs(ours - ref).max()), 1e-6)

    def test_spectrogram_frames(self):
        x = torch.from_numpy(voice(1.0, 40000)).view(1, -1)
        s = mel.spectrogram(x, 2048, 400, 2048)
        self.assertEqual(s.shape, (1, 1025, 100))
        m = mel.mel_spectrogram(x, 40000, 2048, 125, 400, 2048)
        self.assertEqual(m.shape, (1, 125, 100))
        self.assertTrue(torch.isfinite(m).all())
        # El tono de 180 Hz cae en el bin 9 (40000/2048 = 19,5 Hz por bin).
        self.assertIn(int(s[0, :, 50].argmax()), (8, 9, 10))


class LossTest(unittest.TestCase):
    def test_losses(self):
        ones = [torch.ones(2, 5)]
        zeros = [torch.zeros(2, 5)]
        self.assertAlmostEqual(float(train_model.discriminator_loss(ones, zeros)), 0.0)
        self.assertAlmostEqual(float(train_model.discriminator_loss(zeros, ones)), 2.0)
        self.assertAlmostEqual(float(train_model.generator_loss(ones)), 0.0)
        self.assertAlmostEqual(float(train_model.generator_loss(zeros)), 1.0)
        f = [[torch.ones(3)]]
        self.assertAlmostEqual(float(train_model.feature_loss(f, [[torch.zeros(3)]])), 2.0)
        z = torch.randn(1, 4, 10)
        lg = torch.zeros(1, 4, 10)
        mask = torch.ones(1, 1, 10)
        # KL de dos gaussianas iguales: 0 (z_p = m_p, mismas varianzas).
        self.assertAlmostEqual(float(train_model.kl_loss(z, lg, z, lg, mask)), -0.5 * 4, places=5)

    def test_discriminator_shapes(self):
        D = train_model.MultiPeriodDiscriminator()
        self.assertEqual(len(D.discriminators), 9)
        y = torch.randn(2, 1, 6400)
        r, g, fr, fg = D(y, y * 0.5)
        self.assertEqual(len(r), 9)
        self.assertTrue(all(a.shape == b.shape for a, b in zip(r, g)))


class DatasetTest(unittest.TestCase):
    def test_split_on_silence(self):
        sr = 40000
        x = np.concatenate([np.zeros(sr), voice(2.0, sr), np.zeros(int(0.2 * sr)), voice(1.0, sr, seed=1),
                            np.zeros(sr), voice(1.5, sr, seed=2), np.zeros(sr // 2)]).astype(np.float32)
        ch = dataset.split_on_silence(x, sr)
        # El hueco de 0,2 s no corta; el de 1 s si.
        self.assertEqual(len(ch), 2)
        s0, e0, snd0 = ch[0]
        self.assertAlmostEqual(snd0, 3.0, delta=0.05)
        self.assertAlmostEqual(s0 / sr, 0.8, delta=0.03)
        self.assertAlmostEqual(e0 / sr, 4.4, delta=0.05)
        self.assertAlmostEqual(ch[1][2], 1.5, delta=0.05)
        self.assertEqual(dataset.split_on_silence(np.zeros(sr, np.float32), sr), [])

    def test_pieces(self):
        sr = 40000
        p = dataset.pieces_of(int(10 * sr), sr)
        self.assertEqual(p[0], (0, int(3.7 * sr)))
        self.assertEqual(p[1][0], int(3.4 * sr))
        self.assertEqual(p[-1][1], int(10 * sr))
        self.assertTrue(all(b - a <= int(4.0 * sr) for a, b in p))
        self.assertEqual(dataset.pieces_of(int(3.9 * sr), sr), [(0, int(3.9 * sr))])
        self.assertEqual(dataset.pieces_of(int(0.3 * sr), sr), [])

    def test_clipping_and_normalize(self):
        x = voice(1.0, 40000, amp=0.5)
        self.assertFalse(dataset.is_clipped(x))
        y = np.clip(x * 4, -1, 1)
        self.assertTrue(dataset.is_clipped(y))
        n = dataset.normalize(x)
        self.assertAlmostEqual(float(np.max(np.abs(n))), 0.675 + 0.25 * float(np.max(np.abs(x))), places=4)
        self.assertIsNone(dataset.normalize(np.zeros(100, np.float32)))

    def test_prepare_audio_report(self):
        sr = 44100
        with tempfile.TemporaryDirectory() as d:
            good = os.path.join(d, "voz.wav")
            audio_io.write_wav_float(good, np.concatenate([np.zeros(sr), voice(9.0, sr), np.zeros(sr),
                                                           voice(0.3, sr, seed=3), np.zeros(sr)]), sr)
            hot = os.path.join(d, "saturada.wav")
            audio_io.write_wav_float(hot, np.clip(voice(2.0, sr, seed=4) * 5, -1, 1), sr)
            silent = os.path.join(d, "silencio.wav")
            audio_io.write_wav_float(silent, np.zeros(sr * 2, np.float32), sr)
            bad = os.path.join(d, "roto.wav")
            with open(bad, "wb") as f:
                f.write(b"RIFF1234WAVEjunk")
            out = os.path.join(d, "ds")
            ids, rep = dataset.prepare_audio([good, hot, silent, bad], 40000, out)
            self.assertEqual(rep["files"], 4)
            self.assertEqual(rep["silent_files"], 1)
            self.assertEqual(len(rep["unreadable"]), 1)
            self.assertEqual(rep["unreadable"][0]["file"], "roto.wav")
            self.assertGreaterEqual(rep["clipped_pieces"], 1)
            self.assertGreater(rep["short_seconds"], 0)
            self.assertAlmostEqual(rep["input_seconds"], 12.3 + 2 + 2, delta=0.05)
            self.assertEqual(rep["pieces"], len(ids))
            self.assertEqual(len(ids), 3)
            for pid in ids:
                a, s = audio_io.read_wav(os.path.join(out, "0_gt", pid + ".wav"))
                b, s16 = audio_io.read_wav(os.path.join(out, "1_16k", pid + ".wav"))
                self.assertEqual((s, s16), (40000, 16000))
                self.assertAlmostEqual(len(a) / 40000, len(b) / 16000, delta=0.001)
                self.assertLessEqual(float(np.abs(a).max()), 0.9 + 1e-4)

    def test_split_ids(self):
        ids = ["p%02d" % i for i in range(45)]
        tr, va = dataset.split_ids(ids)
        self.assertEqual(va, ["p10", "p30"])
        self.assertEqual(len(tr) + len(va), 45)
        self.assertEqual(dataset.split_ids(ids[:9]), (ids[:9], []))


class TrainLoopTest(unittest.TestCase):
    def _run(self, req, pause_at=None):
        steps, epochs = [], []

        def on_step(epoch, total, step, n, g, losses, sec):
            steps.append((epoch, step, g, losses))
            if pause_at is not None and g == pause_at:
                open(req["pause_file"], "w").close()

        status = trainer.run(req, on_step, lambda e: epochs.append(e))
        return status, steps, epochs

    def test_pause_resume_matches_uninterrupted(self):
        torch.set_num_threads(2)
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            fake_dataset(a, n_items=7)
            fake_dataset(b, n_items=7)
            st, steps_a, ep_a = self._run(tiny_req(a, save_every=2))
            self.assertEqual(st, "done")
            self.assertEqual([e["epoch"] for e in ep_a], [1, 2])
            self.assertEqual(len(steps_a), 6)  # 6 trozos de entrenamiento / lote 2 = 3 pasos x 2 epocas
            self.assertIsNotNone(ep_a[0]["val_mel"])
            pf = os.path.join(b, "pausa.flag")
            st1, s1, e1 = self._run(tiny_req(b, save_every=2, pause_file=pf), pause_at=2)
            self.assertEqual(st1, "paused")
            self.assertFalse(os.path.exists(pf))
            self.assertEqual(len(s1), 2)
            self.assertEqual(e1, [])
            st2, s2, e2 = self._run(tiny_req(b, save_every=2, pause_file=pf, resume=True), pause_at=4)
            self.assertEqual(st2, "paused")  # pausa justo al acabar la epoca 1
            self.assertEqual([e["epoch"] for e in e2], [1])
            st3, s3, e3 = self._run(tiny_req(b, save_every=2, pause_file=pf, resume=True))
            self.assertEqual(st3, "done")
            self.assertEqual([x[2] for x in s1 + s2 + s3], list(range(1, 7)))
            for x, y in zip(steps_a, s1 + s2 + s3):
                self.assertEqual(x[3], y[3])
            ga = torch.load(os.path.join(a, "checkpoints", "latest.pt"), weights_only=True)
            gb = torch.load(os.path.join(b, "checkpoints", "latest.pt"), weights_only=True)
            for k in ga["G"]:
                self.assertTrue(torch.equal(ga["G"][k], gb["G"][k]), k)
            for k in ga["D"]:
                self.assertTrue(torch.equal(ga["D"][k], gb["D"][k]), k)
            ha, hb = ga["state"]["history"], gb["state"]["history"]
            for x, y in zip(ha, hb):
                for k in trainer.LOSS_KEYS + ("val_mel", "lr"):
                    self.assertEqual(x[k], y[k], k)

    def test_resume_rejects_other_batch(self):
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=5)
            self._run(tiny_req(d, epochs=1))
            with self.assertRaises(ValueError):
                trainer.run(tiny_req(d, epochs=2, batch_size=1, resume=True), lambda *a: None, lambda e: None)

    def test_mel_loss_goes_down(self):
        torch.set_num_threads(2)
        with tempfile.TemporaryDirectory() as d:
            fake_dataset(d, n_items=3, n_val=1)
            st, steps, ep = self._run(tiny_req(d, epochs=40, batch_size=2, save_every=40))
            self.assertEqual(st, "done")
            mels = [s[3]["loss_mel"] for s in steps]
            first, last = np.mean(mels[:5]), np.mean(mels[-5:])
            self.assertLess(last, first * 0.8, (first, last))
            self.assertLess(ep[-1]["val_mel"], ep[0]["val_mel"])


def _index_feats(n, seed=0):
    rng = np.random.RandomState(seed)
    centers = rng.randn(8, 768).astype(np.float32) * 3
    return (centers[rng.randint(0, 8, n)] + rng.randn(n, 768) * 0.3).astype(np.float32)


class IndexAndFileTest(unittest.TestCase):
    def setUp(self):
        try:
            import faiss  # noqa: F401
        except ImportError:
            self.skipTest("faiss no instalado")

    def test_index_flat_and_ivf(self):
        from surge_voice.pipeline import Index

        small = _index_feats(60)
        idx, n_ivf = surgevoice.build_index(small)
        self.assertEqual(n_ivf, 1)
        big = _index_feats(5000, 1)
        idx2, n2 = surgevoice.build_index(big)
        self.assertEqual(n2, min(int(16 * np.sqrt(5000)), 5000 // 39))
        self.assertEqual(idx2.ntotal, 5000)
        tiny, n0 = surgevoice.build_index(_index_feats(20, 2))
        self.assertEqual(n0, 0)
        self.assertEqual(tiny.ntotal, 20)
        for ix in (idx, idx2, tiny):
            back = surgevoice.index_from_bytes(surgevoice.index_to_bytes(ix))
            self.assertEqual(back.ntotal, ix.ntotal)
            w = Index(index=back)
            self.assertEqual(w.big.shape, (ix.ntotal, 768))
            q = torch.from_numpy(w.big[:3] + 0.001).unsqueeze(0)
            out = w.blend(q, 1.0)
            self.assertEqual(tuple(out.shape), (1, 3, 768))
            # Cada vector esta en el indice: la mezcla queda muy cerca de el.
            self.assertLess(float((out - q).abs().max()), 0.5)

    def _weights(self):
        torch.manual_seed(3)
        G = train_model.TrainSynth(TINY["model"], 16)
        return G.export_weights()

    def _manifest(self):
        return {"name": "Prueba ñ", "creator": "RICJURAM", "consent": {"own_voice": True},
                "rvc": {"version": "v2", "f0": True, "sample_rate": 40000, "sr": "40k", "config": TINY["model"]}}

    def test_safetensors_roundtrip(self):
        t = {"a": torch.randn(3, 4).half(), "b": torch.arange(5), "c": torch.randn(2).float(), "e": torch.zeros(0)}
        back = surgevoice.read_safetensors(surgevoice.safetensors_bytes(t, {"x": 1}))
        self.assertEqual(sorted(back), sorted(t))
        for k in t:
            self.assertEqual(back[k].dtype, t[k].dtype)
            self.assertTrue(torch.equal(back[k], t[k]))

    def test_safetensors_rejects_bad_offsets(self):
        raw = surgevoice.safetensors_bytes({"a": torch.ones(4), "b": torch.ones(2)})
        n = struct.unpack("<Q", raw[:8])[0]
        header = json.loads(raw[8 : 8 + n])
        body = raw[8 + n :]

        def build(h, b=body):
            hb = json.dumps(h).encode()
            return struct.pack("<Q", len(hb)) + hb + b

        h = json.loads(json.dumps(header))
        h["b"]["data_offsets"] = [0, 8]  # solapa con a
        with self.assertRaises(ValueError):
            surgevoice.read_safetensors(build(h))
        h = json.loads(json.dumps(header))
        h["a"]["data_offsets"] = [0, 400]
        with self.assertRaises(ValueError):
            surgevoice.read_safetensors(build(h))
        with self.assertRaises(ValueError):
            surgevoice.read_safetensors(build(header, body + b"xx"))
        h = json.loads(json.dumps(header))
        h["a"]["dtype"] = "O"
        with self.assertRaises(ValueError):
            surgevoice.read_safetensors(build(h))
        with self.assertRaises(ValueError):
            surgevoice.read_safetensors(struct.pack("<Q", 1 << 40) + b"{}")

    def test_surgevoice_roundtrip_and_inference(self):
        w = self._weights()
        idx, _ = surgevoice.build_index(_index_feats(500))
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "voz.surgevoice")
            surgevoice.write_surgevoice(p, w, self._manifest(), surgevoice.index_to_bytes(idx))
            ck, man, ib = surgevoice.read_surgevoice(p)
            self.assertEqual(man["name"], "Prueba ñ")
            self.assertEqual(man["format"], "surgevoice")
            self.assertEqual(sorted(man["files"]), ["model.index", "model.safetensors"])
            self.assertEqual(surgevoice.index_from_bytes(ib).ntotal, 500)
            for k in w:
                self.assertTrue(torch.equal(ck["weight"][k], w[k]))
            m, info = synth.load_rvc_model(ck)
            self.assertEqual(info["version"], "v2")
            self.assertEqual(sorted(zipfile.ZipFile(p).namelist()), ["manifest.json", "model.index", "model.safetensors"])

    def _rewrite(self, src, dst, edit):
        with zipfile.ZipFile(src) as z:
            files = {n: z.read(n) for n in z.namelist()}
        edit(files)
        with zipfile.ZipFile(dst, "w") as z:
            for n, b in files.items():
                z.writestr(n, b)

    def test_surgevoice_rejects_tampering(self):
        w = self._weights()
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "voz.surgevoice")
            surgevoice.write_surgevoice(p, w, self._manifest())
            surgevoice.read_surgevoice(p)
            q = os.path.join(d, "mal.surgevoice")

            def flip(files):
                b = bytearray(files["model.safetensors"])
                b[-1] ^= 1
                files["model.safetensors"] = bytes(b)

            def extra(files):
                files["../fuera.py"] = b"print(1)"

            def extra2(files):
                files["notas.txt"] = b"hola"

            def no_model(files):
                del files["model.safetensors"]

            def other_format(files):
                m = json.loads(files["manifest.json"])
                m["format"] = "otro"
                files["manifest.json"] = json.dumps(m).encode()

            def newer(files):
                m = json.loads(files["manifest.json"])
                m["format_version"] = 99
                files["manifest.json"] = json.dumps(m).encode()

            def missing_index(files):
                m = json.loads(files["manifest.json"])
                m["files"]["model.index"] = {"sha256": "0" * 64, "bytes": 1}
                files["manifest.json"] = json.dumps(m).encode()

            for edit in (flip, extra, extra2, no_model, other_format, newer, missing_index):
                self._rewrite(p, q, edit)
                with self.assertRaises(ValueError, msg=edit.__name__):
                    surgevoice.read_surgevoice(q)
            with open(q, "wb") as f:
                f.write(b"no es un zip")
            with self.assertRaises(ValueError):
                surgevoice.read_surgevoice(q)


def run_worker(cmd, req, d):
    rp = os.path.join(d, cmd + ".json")
    with open(rp, "w", encoding="utf-8") as f:
        json.dump(req, f)
    p = subprocess.run([sys.executable, "-I", os.path.join(WORKER, "voice_worker.py"), cmd, rp],
                       capture_output=True, text=True, timeout=3600)
    events = [json.loads(l) for l in p.stdout.splitlines() if l.strip()]
    return p.returncode, events


class WorkerTrainTest(unittest.TestCase):
    def test_train_and_export_with_tiny_model(self):
        with tempfile.TemporaryDirectory() as d:
            run_dir = os.path.join(d, "Mi voz ñ")
            fake_dataset(run_dir, n_items=5)
            rc, ev = run_worker("train", {"run_dir": run_dir, "epochs": 2, "batch_size": 2, "device": "cpu",
                                          "config": TINY, "threads": 2, "save_every": 1}, d)
            self.assertEqual(rc, 0, ev[-1:])
            kinds = [e["event"] for e in ev]
            self.assertEqual(kinds.count("epoch"), 2)
            self.assertEqual(kinds.count("step"), 4)
            st = [e for e in ev if e["event"] == "step"][-1]
            self.assertEqual((st["epoch"], st["epochs"], st["step"], st["steps"], st["global_step"]), (2, 2, 2, 2, 4))
            self.assertGreater(st["sec_per_step"], 0)
            self.assertEqual(ev[-1], {"event": "result", "status": "done", "device": "cpu"})
            out = os.path.join(d, "Mi voz.surgevoice")
            exp = os.path.join(run_dir, "export")
            rc, ev = run_worker("export", {"run_dir": run_dir, "name": "Mi voz", "creator": "RICJURAM",
                                           "consent": {"own_voice": True, "statement": "Es mi voz"},
                                           "app_version": "0.6.0", "output": out, "export_dir": exp}, d)
            self.assertEqual(rc, 0, ev[-1:])
            res = ev[-1]
            self.assertEqual(res["epochs"], 2)
            self.assertTrue(os.path.isfile(res["pth"]))
            self.assertTrue(os.path.isfile(res["index"]))
            self.assertEqual(res["vectors"], 5 * 60)
            rc, ev = run_worker("inspect", {"model": out}, d)
            self.assertEqual(rc, 0, ev[-1:])
            info = ev[-1]
            self.assertEqual(info["surgevoice"]["creator"], "RICJURAM")
            self.assertTrue(info["surgevoice"]["consent"]["own_voice"])
            self.assertEqual(info["surgevoice"]["training"]["epochs"], 2)
            rc, ev = run_worker("inspect", {"model": res["pth"]}, d)
            self.assertEqual(rc, 0, ev[-1:])
            # Un dataset nuevo borra el punto de control anterior.
            self.assertTrue(os.path.isfile(os.path.join(run_dir, "checkpoints", "latest.pt")))

    def test_bad_requests(self):
        with tempfile.TemporaryDirectory() as d:
            rc, ev = run_worker("train", {"run_dir": os.path.join(d, "nada"), "epochs": 1, "device": "cpu", "config": TINY}, d)
            self.assertEqual(rc, 1)
            self.assertEqual(ev[-1]["event"], "error")
            rc, ev = run_worker("dataset", {"run_dir": d, "inputs": [], "sample_rate": "22k", "base_dir": d}, d)
            self.assertEqual(rc, 1)
            self.assertIn("22k", ev[-1]["message"])


@unittest.skipUnless(HAS_BASE, "SURGE_VOICE_BASE no apunta a los modelos base")
class WorkerDatasetWithBaseTest(unittest.TestCase):
    def test_dataset_then_train_then_convert(self):
        sr = 44100
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "fuente.wav")
            parts = []
            for i in range(8):
                parts += [voice(2.5, sr, 140 + 15 * i, seed=i), np.zeros(sr // 2, np.float32)]
            audio_io.write_wav_float(src, np.concatenate(parts), sr)
            run_dir = os.path.join(d, "voz")
            rc, ev = run_worker("dataset", {"run_dir": run_dir, "inputs": [src], "sample_rate": "40k",
                                            "base_dir": BASE, "device": "cpu", "threads": 2}, d)
            self.assertEqual(rc, 0, ev[-1:])
            rep = ev[-1]
            self.assertEqual(rep["pieces"], 8)
            self.assertAlmostEqual(rep["kept_seconds"], 8 * 2.9, delta=1.0)
            ds = os.path.join(run_dir, "dataset")
            with open(os.path.join(ds, "dataset.json"), encoding="utf-8") as f:
                pid = json.load(f)["train"][0]
            f0 = np.load(os.path.join(ds, "2b_f0nsf", pid + ".npy"))
            feat = np.load(os.path.join(ds, "3_feature768", pid + ".npy"))
            self.assertEqual(feat.shape[1], 768)
            self.assertAlmostEqual(len(f0) / 2, feat.shape[0], delta=2)
            voiced = f0[f0 > 0]
            self.assertGreater(len(voiced), len(f0) * 0.6)
            self.assertAlmostEqual(float(np.median(voiced)), 140.0, delta=8)
            rc, ev = run_worker("train", {"run_dir": run_dir, "epochs": 1, "batch_size": 4, "device": "cpu",
                                          "config": TINY, "threads": 2}, d)
            self.assertEqual(rc, 0, ev[-1:])
            out = os.path.join(d, "voz.surgevoice")
            rc, ev = run_worker("export", {"run_dir": run_dir, "name": "voz", "output": out, "consent": {"own_voice": True}}, d)
            self.assertEqual(rc, 0, ev[-1:])
            conv = os.path.join(d, "convertida.wav")
            rc, ev = run_worker("convert", {"model": out, "input": src, "output": conv, "base_dir": BASE, "device": "cpu",
                                            "index_rate": 0.5, "out_sr": 40000}, d)
            self.assertEqual(rc, 0, ev[-1:])
            y, s = audio_io.read_wav(conv)
            self.assertEqual(s, 40000)
            self.assertAlmostEqual(len(y) / s, len(np.concatenate(parts)) / sr, delta=0.05)


@unittest.skipUnless(HAS_PRE40, "Faltan los preentrenados de 40k en SURGE_VOICE_BASE/pretrained_v2")
class PretrainedTest(unittest.TestCase):
    def test_pretrained_40k_loads_strict(self):
        g = torch.load(os.path.join(PRE40, "f0G40k.pth"), map_location="cpu", weights_only=True)["model"]
        dd = torch.load(os.path.join(PRE40, "f0D40k.pth"), map_location="cpu", weights_only=True)["model"]
        cfg = train_model.CONFIGS["40k"]
        G = train_model.TrainSynth(cfg["model"], cfg["segment"] // cfg["hop"])
        G.load_state_dict(g, strict=True)
        D = train_model.MultiPeriodDiscriminator()
        D.load_state_dict(dd, strict=True)
        self.assertEqual(sum(p.numel() for p in G.parameters()), 36458818)
        self.assertEqual(sum(p.numel() for p in D.parameters()), 71410594)


if __name__ == "__main__":
    unittest.main()
