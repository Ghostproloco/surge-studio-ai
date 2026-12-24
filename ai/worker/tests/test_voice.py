"""Pruebas del motor de Voice Lab (python -m unittest desde ai/worker).

Solo usan datos sinteticos. Las pruebas que necesitan los modelos base
(HuBERT y RMVPE) se ejecutan si SURGE_VOICE_BASE apunta a la carpeta donde
fetch-base los dejo; si no, se omiten y unittest lo dice.
"""
import io
import json
import math
import os
import pickle
import subprocess
import sys
import tempfile
import unittest

import numpy as np
import torch

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))

from surge_voice import audio_io, pipeline, safe_load, synth  # noqa: E402

BASE = os.environ.get("SURGE_VOICE_BASE", "")
HAS_BASE = bool(BASE) and os.path.isfile(os.path.join(BASE, "rmvpe.pt"))

CFG_V2_40K = [1025, 32, 192, 192, 768, 2, 6, 3, 0, "1", [3, 7, 11], [[1, 3, 5]] * 3, [10, 10, 2, 2], 512, [16, 16, 4, 4], 109, 256, 40000]
CFG_V2_48K = [1025, 32, 192, 192, 768, 2, 6, 3, 0, "1", [3, 7, 11], [[1, 3, 5]] * 3, [12, 10, 2, 2], 512, [24, 20, 4, 4], 109, 256, "48k"]
CFG_V2_32K = [513, 32, 192, 192, 768, 2, 6, 3, 0, "1", [3, 7, 11], [[1, 3, 5]] * 3, [10, 8, 2, 2], 512, [20, 16, 4, 4], 109, 256, 32000]
CFG_V1_40K = list(CFG_V2_40K)
CFG_SMALL = [513, 32, 32, 32, 64, 2, 2, 3, 0, "2", [3, 5], [[1, 3], [1, 3]], [10, 8, 2, 2], 64, [20, 16, 4, 4], 4, 16, 32000]

WN_PREFIXES = ("dec.ups.", "dec.resblocks.", ".enc.in_layers.", ".enc.res_skip_layers.", ".enc.cond_layer")


def make_rvc_ckpt(cfg, version="v2", f0=1, seed=0, scale=0.02):
    """Crea un .pth con el mismo formato que exporta RVC: pesos con
    weight_norm (weight_g/weight_v) en las capas donde RVC la usa."""
    torch.manual_seed(seed)
    m = synth.Synthesizer(cfg, version, bool(f0))
    with torch.no_grad():
        for p in m.parameters():
            p.add_(torch.randn_like(p) * scale)
    sd = {}
    for k, v in m.state_dict().items():
        if k.endswith(".weight") and any(s in k for s in WN_PREFIXES) and v.dim() == 3:
            vv = v * 3.7
            g = vv.pow(2).sum(dim=(1, 2), keepdim=True).sqrt() / 3.7
            sd[k[:-6] + "weight_v"] = vv
            sd[k[:-6] + "weight_g"] = g
        else:
            sd[k] = v
    buf = io.BytesIO()
    torch.save({"weight": sd, "config": cfg, "info": "prueba", "sr": "40k", "f0": f0, "version": version}, buf)
    return m, buf.getvalue()


def naive_rel_attention(att, x):
    """Atencion con posiciones relativas escrita con bucles, segun la
    definicion (para comprobar la version vectorizada)."""
    b, c, t = x.shape
    h, k, w = att.h, att.k, att.window
    q = att.conv_q(x).view(b, h, k, t)[0] / math.sqrt(k)
    kk = att.conv_k(x).view(b, h, k, t)[0]
    v = att.conv_v(x).view(b, h, k, t)[0]
    ek, ev = att.emb_rel_k[0], att.emb_rel_v[0]
    out = torch.zeros(h, k, t)
    for hh in range(h):
        for i in range(t):
            s = torch.zeros(t)
            for j in range(t):
                s[j] = q[hh, :, i] @ kk[hh, :, j]
                if abs(j - i) <= w:
                    s[j] += q[hh, :, i] @ ek[j - i + w]
            p = torch.softmax(s, 0)
            o = (v[hh] * p[None, :]).sum(1)
            for j in range(t):
                if abs(j - i) <= w:
                    o = o + p[j] * ev[j - i + w]
            out[hh, :, i] = o
    return att.conv_o(out.reshape(1, c, t))


class TestSynth(unittest.TestCase):
    def test_relative_attention_matches_definition(self):
        torch.manual_seed(3)
        att = synth.RelAttention(16, 2, window=4)
        with torch.no_grad():
            att.emb_rel_k.normal_()
            att.emb_rel_v.normal_()
            for t in (3, 5, 13):
                x = torch.randn(1, 16, t)
                mask = torch.ones(1, 1, t, t)
                a = att(x, mask)
                b = naive_rel_attention(att, x)
                self.assertLess(float((a - b).abs().max()), 1e-4, "t=%d" % t)

    def test_sine_source_frequency_and_unvoiced_noise(self):
        src = synth.SineSource(40000)
        with torch.no_grad():
            src.l_linear.weight.fill_(1.0)
            src.l_linear.bias.zero_()
            f0 = torch.full((1, 200), 220.0)
            f0[:, 100:] = 0.0
            torch.manual_seed(0)
            y = src(f0, 400)[0, :, 0].numpy()
        self.assertEqual(len(y), 200 * 400)
        voiced = y[4000:36000]
        spec = np.abs(np.fft.rfft(voiced * np.hanning(len(voiced))))
        peak = np.argmax(spec) * 40000 / len(voiced)
        self.assertAlmostEqual(peak, 220.0, delta=2.0)
        self.assertAlmostEqual(float(np.std(y[44000:])), math.tanh(0.1 / 3), delta=0.004)

    def test_formats_load_and_match(self):
        for cfg, ver, f0 in ((CFG_V2_40K, "v2", 1), (CFG_V2_48K, "v2", 1), (CFG_V2_32K, "v2", 1), (CFG_V1_40K, "v1", 1),
                             (CFG_V2_40K, "v2", 0), (CFG_SMALL, "v2", 1)):
            orig, raw = make_rvc_ckpt(cfg, ver, f0)
            ckpt = torch.load(io.BytesIO(raw), weights_only=True)
            mine, info = synth.load_rvc_model(ckpt)
            self.assertEqual(info["version"], ver)
            self.assertEqual(info["f0"], bool(f0))
            T = 37
            phone = torch.randn(1, T, 768 if ver == "v2" else 256)
            pitchf = torch.full((1, T), 180.0)
            pitch = torch.randint(1, 255, (1, T))
            L, sid = torch.tensor([T]), torch.tensor([1])
            torch.manual_seed(5)
            a = orig.infer(phone, L, pitch, pitchf, sid)
            torch.manual_seed(5)
            b = mine.infer(phone, L, pitch, pitchf, sid)
            self.assertEqual(a.shape[-1], T * int(np.prod(cfg[12])), cfg[-1])
            self.assertLess(float((a - b).abs().max()), 1e-4)
            self.assertEqual(info["sample_rate"], {"48k": 48000}.get(cfg[-1], cfg[-1]))

    def test_rejects_wrong_files(self):
        with self.assertRaises(ValueError):
            synth.load_rvc_model({"model": {}})
        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        ckpt = torch.load(io.BytesIO(raw), weights_only=True)
        ckpt["version"] = "v1"
        with self.assertRaises(ValueError):
            synth.load_rvc_model(ckpt)


class _Evil:
    def __init__(self, path):
        self.path = path

    def __reduce__(self):
        import pathlib

        return (pathlib.Path.touch, (pathlib.Path(self.path),))


class TestSafeLoad(unittest.TestCase):
    def test_weights_only_rejects_code(self):
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "ejecutado")
            p = os.path.join(d, "malo.pth")
            torch.save({"weight": {}, "x": _Evil(marker)}, p)
            with self.assertRaises(Exception):
                safe_load.load_weights_only(p)
            self.assertFalse(os.path.exists(marker))

    def test_restricted_unpickler_never_runs_code(self):
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "ejecutado")
            p = os.path.join(d, "fairseq.pt")
            torch.save({"model": {"a": torch.ones(2)}, "cfg": _Evil(marker)}, p)
            digest = safe_load.sha256_file(p)
            sd = safe_load.load_pinned_fairseq_state(p, digest)
            self.assertFalse(os.path.exists(marker))
            self.assertTrue(torch.equal(sd["a"], torch.ones(2)))
            with self.assertRaises(ValueError):
                safe_load.load_pinned_fairseq_state(p, "0" * 64)


class TestAudio(unittest.TestCase):
    def test_wav_round_trip(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "x ñ.wav")
            x = np.random.RandomState(0).randn(1000, 2).astype(np.float32) * 0.5
            audio_io.write_wav_float(p, x, 44100)
            y, sr = audio_io.read_wav(p)
            self.assertEqual(sr, 44100)
            self.assertTrue(np.array_equal(x, y))

    def test_rms_envelope_mix(self):
        sr = 16000
        t = np.arange(sr * 3) / sr
        src = (np.sin(2 * np.pi * 200 * t) * np.where(t < 1.5, 0.5, 0.05)).astype(np.float32)
        out = (np.sin(2 * np.pi * 300 * t) * 0.3).astype(np.float32)
        y = pipeline.mix_rms(src, out.copy(), sr, 0.0)
        # Con rate=0 la conversion adopta la envolvente de la entrada.
        self.assertAlmostEqual(float(np.sqrt(np.mean(y[2000:8000] ** 2))), 0.5 / math.sqrt(2), delta=0.03)
        self.assertLess(float(np.sqrt(np.mean(y[36000:44000] ** 2))), 0.06)
        self.assertTrue(np.array_equal(pipeline.mix_rms(src, out, sr, 1.0), out))

    def test_f0_coarse(self):
        c = pipeline.f0_to_coarse(np.array([0.0, 50.0, 1100.0, 5000.0, 220.0]))
        self.assertEqual(list(c[:4]), [1, 1, 255, 255])
        self.assertTrue(1 < c[4] < 255)


class FakeHubert:
    def extract(self, wav, version):
        n = (wav.shape[1] - 400) // 320 + 1
        torch.manual_seed(1)
        return torch.randn(1, n, 768 if version == "v2" else 256) * 0.1


class FakeRmvpe:
    def f0(self, audio):
        return np.full(len(audio) // 160 + 1, 150.0)


class TestPipeline(unittest.TestCase):
    def setUp(self):
        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        self.model, self.info = synth.load_rvc_model(torch.load(io.BytesIO(raw), weights_only=True))

    def test_length_matches_input_and_is_deterministic(self):
        conv = pipeline.Converter(FakeHubert(), FakeRmvpe())
        for sec, sr_in, sr_out in ((1.37, 44100, 48000), (2.0, 48000, 44100), (0.5, 16000, 32000)):
            x = (np.random.RandomState(2).randn(int(sec * sr_in)) * 0.1).astype(np.float32)
            stages = []
            y = conv.convert(x, sr_in, self.model, "v2", sr_out, transpose=3, protect=0.3, rms_mix=0.5,
                             progress=lambda s, v: stages.append(v))
            self.assertEqual(len(y), int(round(len(x) * sr_out / sr_in)))
            self.assertTrue(np.isfinite(y).all())
            self.assertEqual(stages[-1], 1.0)
            self.assertEqual(stages, sorted(stages))
            y2 = conv.convert(x, sr_in, self.model, "v2", sr_out, transpose=3, protect=0.3, rms_mix=0.5)
            self.assertTrue(np.array_equal(y, y2))

    def test_long_input_is_split_at_quiet_points(self):
        conv = pipeline.Converter(FakeHubert(), FakeRmvpe())
        sr = 16000
        x = (np.random.RandomState(3).randn(sr * 45) * 0.05).astype(np.float32)
        x[sr * 36 : sr * 37] *= 0.001  # hueco silencioso donde cortar
        stages, pieces, vc = [], [], conv.vc
        conv.vc = lambda *a, **k: pieces.append(1) or vc(*a, **k)
        y = conv.convert(x, sr, self.model, "v2", sr, progress=lambda s, v: stages.append((s, v)))
        self.assertEqual(len(y), len(x))
        self.assertEqual(len(pieces), 2)
        steps = [v for s, v in stages if s == "Convirtiendo la voz"]
        self.assertGreaterEqual(len(steps), 9)  # avanza cada 5 s de voz, no solo al acabar cada trozo
        self.assertEqual(steps, sorted(steps))

    def test_voice_in_parts_is_the_same_voice(self):
        """Generar por tramos (menos memoria, avance de verdad) da la misma voz que de una vez, en todas las frecuencias."""
        from surge_voice.synth import Generator

        shapes = {32000: ([10, 8, 2, 2], [20, 16, 4, 4]), 40000: ([10, 10, 2, 2], [16, 16, 4, 4]), 48000: ([12, 10, 2, 2], [24, 20, 4, 4]),
                  48001: ([10, 6, 2, 2, 2], [16, 16, 4, 4, 4])}
        for sr, (rates, uks) in shapes.items():
            for with_pitch in (True, False):
                torch.manual_seed(sr)
                g = Generator(16, "1", [3, 7, 11], [[1, 3, 5]] * 3, rates, 32, uks, 8, sr=sr // 10 * 10, nsf=with_pitch).eval()
                x, cond = torch.randn(1, 16, 137), torch.randn(1, 8, 1)
                f0 = torch.linspace(120, 340, 137)[None] if with_pitch else None
                seen = []
                with torch.no_grad():  # la fuente lleva ruido al azar: el mismo en las dos
                    torch.manual_seed(1)
                    whole = g(x, f0, cond)
                    torch.manual_seed(1)
                    parts = g.by_parts(x, f0, cond, 40, seen.append)
                self.assertEqual(whole.shape, parts.shape)
                self.assertGreater(float(whole.abs().max()), 1e-3)
                self.assertLess(float((whole - parts).abs().max()), 2e-5 * float(whole.abs().max()) + 1e-6, (sr, with_pitch))
                self.assertEqual(len(seen), 4)
                self.assertEqual(seen[-1], 1.0)

    def test_cancel_stops_between_parts(self):
        conv = pipeline.Converter(FakeHubert(), FakeRmvpe())
        x = (np.random.RandomState(5).randn(16000 * 20) * 0.05).astype(np.float32)
        seen = []

        def stop():
            return len(seen) >= 2

        with self.assertRaises(KeyboardInterrupt):
            conv.convert(x, 16000, self.model, "v2", 16000, progress=lambda s, v: seen.append(v) if s == "Convirtiendo la voz" else None, cancelled=stop)
        self.assertEqual(len(seen), 2)

    def test_index_blend(self):
        try:
            import faiss
        except ImportError:
            self.skipTest("faiss no instalado")
        rs = np.random.RandomState(0)
        data = rs.randn(500, 768).astype(np.float32)
        ix = faiss.IndexFlatL2(768)
        ix.add(data)
        with tempfile.TemporaryDirectory() as d:
            from surge_voice.surgevoice import write_index_file

            p = os.path.join(d, "voz de Begoña.index")  # en Windows, faiss no sabe abrir una ruta con eñes por su cuenta
            write_index_file(p, ix)
            self.assertEqual(os.listdir(d), ["voz de Begoña.index"])
            index = pipeline.Index(p)
            q = torch.from_numpy(data[:10][None] + 1e-3)
            out = index.blend(q, 1.0)
            self.assertLess(float((out[0] - torch.from_numpy(data[:10])).abs().max()), 1e-2)
            self.assertTrue(torch.equal(index.blend(q, 0.0), q))


@unittest.skipUnless(HAS_BASE, "SURGE_VOICE_BASE sin modelos base")
class TestBaseModels(unittest.TestCase):
    def test_rmvpe_tracks_vibrato(self):
        from surge_voice.rmvpe import RMVPE

        r = RMVPE(torch.load(os.path.join(BASE, "rmvpe.pt"), map_location="cpu", weights_only=True))
        sr = 16000
        t = np.arange(sr * 2) / sr
        for f0 in (110.0, 330.0, 660.0):
            inst = f0 * (1 + 0.01 * np.sin(2 * np.pi * 5 * t))
            ph = 2 * np.pi * np.cumsum(inst) / sr
            x = (sum(np.sin(k * ph) / k for k in range(1, int(7000 / f0))) * 0.2).astype(np.float32)
            est = r.f0(x)[30:-30]
            truth = inst[np.minimum(np.arange(30, 30 + len(est)) * 160, len(inst) - 1)]
            self.assertTrue((est > 0).all())
            self.assertLess(float(np.median(np.abs(1200 * np.log2(est / truth)))), 5.0)
        self.assertFalse((r.f0(np.zeros(sr, np.float32)) > 0).any())

    def test_worker_end_to_end(self):
        _, raw = make_rvc_ckpt(CFG_SMALL, "v2", 1)
        with tempfile.TemporaryDirectory() as d:
            mp = os.path.join(d, "Mi voz ñ.pth")
            with open(mp, "wb") as f:
                f.write(raw)
            sr = 44100
            t = np.arange(int(sr * 1.5)) / sr
            x = (0.3 * np.sin(2 * np.pi * 220 * t)).astype(np.float32)
            inp, outp = os.path.join(d, "entrada.wav"), os.path.join(d, "salida.wav")
            audio_io.write_wav_float(inp, x, sr)
            req = os.path.join(d, "req.json")
            with open(req, "w", encoding="utf-8") as f:
                json.dump({"base_dir": BASE, "model": mp, "input": inp, "output": outp, "out_sr": 48000, "transpose": -2}, f)
            worker = os.path.join(os.path.dirname(HERE), "voice_worker.py")
            r = subprocess.run([sys.executable, "-I", worker, "convert", req], capture_output=True, text=True, timeout=600)
            events = [json.loads(l) for l in r.stdout.splitlines() if l.startswith("{")]
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            res = [e for e in events if e["event"] == "result"][0]
            self.assertEqual(res["frames"], int(round(len(x) * 48000 / sr)))
            y, ysr = audio_io.read_wav(outp)
            self.assertEqual((len(y), ysr), (res["frames"], 48000))
            r2 = subprocess.run([sys.executable, "-I", worker, "inspect", req], capture_output=True, text=True, timeout=600)
            info = [json.loads(l) for l in r2.stdout.splitlines() if l.startswith("{")][-1]
            self.assertEqual((info["version"], info["sample_rate"], info["speakers"]), ("v2", 32000, 4))


if __name__ == "__main__":
    unittest.main()
