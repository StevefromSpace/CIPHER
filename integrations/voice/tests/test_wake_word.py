import contextlib
import io
import os
import tempfile
import unittest

try:
    import numpy as np
except ImportError:  # optional dependency: these tests are skipped without it
    np = None

from integrations.voice import __main__ as voice_main

if np is not None:
    from integrations.voice import wake

RATE = 16000
FRAME_BYTES = 512 * 2
PHRASE = [400, 900, 600, 1400, 700]
OTHER = [1500, 500, 1200, 300, 1700]


def phrase(freqs, seed, speed=1.0, noise=0.01):
    rng = np.random.default_rng(seed)
    parts = []
    for f in freqs:
        t = np.arange(int(0.16 * speed * RATE)) / RATE
        parts.append(0.4 * np.sin(2 * np.pi * f * rng.uniform(0.97, 1.03) * t) * np.hanning(len(t)))
    x = np.concatenate(parts) + noise * rng.standard_normal(sum(len(p) for p in parts))
    return x


def pcm16(x):
    return (np.clip(x, -1, 1) * 32767).astype(np.int16)


def stream(seed, lead=1.0, freqs=PHRASE, tail=1.5, speed=1.0, noise=0.01):
    rng = np.random.default_rng(seed + 100)
    pad = lambda s: noise * rng.standard_normal(int(s * RATE))
    return pcm16(np.concatenate([pad(lead), phrase(freqs, seed, speed, noise), pad(tail)]))


def make_detector(**kw):
    takes = [wake.phrase_features(stream(s, lead=0.3, tail=0.3, speed=sp)) for s, sp in ((1, 1.0), (2, 0.9), (3, 1.1))]
    return wake.WakeDetector(takes, wake.pairwise_threshold(takes), **kw), takes


def run(det, pcm, chunk=512):
    fires = []
    for i in range(0, len(pcm) - chunk + 1, chunk):
        if det.process(pcm[i:i + chunk]):
            fires.append(i)
    return fires


class FakeMic:
    def __init__(self, takes):
        self.frames = [pcm16(t).tobytes() for t in takes]
        self.chunks = []
        for t in takes:
            p = pcm16(t)
            self.chunks += [p[i:i + 512].tobytes() for i in range(0, len(p) - 511, 512)]
        self.i = 0

    def read_frame(self, timeout):
        if self.i >= len(self.chunks):
            return b""
        self.i += 1
        return self.chunks[self.i - 1]


@unittest.skipIf(np is None, "numpy not installed")
class FeatureTest(unittest.TestCase):
    def test_mfcc_shape_and_finite(self):
        feats = wake.mfcc(stream(1))
        self.assertEqual(feats.shape, (1 + (len(stream(1)) - 400) // 160, 13))
        self.assertTrue(np.isfinite(feats).all())
        self.assertLess(abs(feats.mean(axis=0)).max(), 1e-9)

    def test_dtw_self_is_zero_and_other_is_larger(self):
        a = wake.phrase_features(stream(1, lead=0.3, tail=0.3))
        b = wake.phrase_features(stream(1, lead=0.3, tail=0.3, freqs=OTHER))
        same = wake.dtw_distance(a, a)
        self.assertAlmostEqual(same, 0.0, places=6)
        self.assertGreater(wake.dtw_distance(a, b), same + 1.0)

    def test_template_roundtrip_without_pickle(self):
        _, takes = make_detector()
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "hey.npz")
            wake.save_templates(path, takes, 4.5)
            loaded, thr = wake.load_templates(path)
        self.assertEqual(thr, 4.5)
        self.assertEqual([t.shape for t in loaded], [t.shape for t in takes])
        self.assertTrue(all(np.allclose(a, b) for a, b in zip(loaded, takes)))

    def test_load_rejects_pickle_and_garbage(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "bad.npz")
            np.savez(path, feats=np.array([object()], dtype=object))  # pickled object array
            with self.assertRaises(wake.WakeError):
                wake.load_templates(path)
            junk = os.path.join(d, "junk.npz")
            with open(junk, "wb") as fh:
                fh.write(b"not a zip")
            with self.assertRaises(wake.WakeError):
                wake.load_templates(junk)


@unittest.skipIf(np is None, "numpy not installed")
class DetectorTest(unittest.TestCase):
    def test_fires_on_enrolled_phrase_in_noise(self):
        det, _ = make_detector()
        self.assertTrue(run(det, stream(7, lead=1.0, tail=1.0, noise=0.02)))

    def test_does_not_fire_on_other_phrase_or_silence(self):
        det, _ = make_detector()
        self.assertEqual(run(det, stream(8, freqs=OTHER)), [])
        self.assertEqual(run(det, np.zeros(RATE * 4, dtype=np.int16)), [])

    def test_silence_never_runs_dtw(self):
        det, _ = make_detector()
        det._best_distance = lambda: self.fail("DTW ran on silence")
        run(det, np.zeros(RATE * 4, dtype=np.int16))

    def test_refractory_period(self):
        det, _ = make_detector(refractory_s=2.0)
        gap = lambda s: np.zeros(int(s * RATE), dtype=np.int16)
        p = stream(9, lead=0.3, tail=0.1)
        self.assertEqual(len(run(det, np.concatenate([p, gap(0.2), p]))), 1)  # second say inside 2 s: ignored
        det2, _ = make_detector(refractory_s=2.0)
        self.assertEqual(len(run(det2, np.concatenate([p, gap(3.0), p]))), 2)  # after the refractory: fires again

    def test_trigger_wrapper_feed_and_fired(self):
        det, _ = make_detector()
        trigger = wake.WakeWordTrigger(det)
        data = stream(10).tobytes()
        self.assertFalse(trigger.fired())
        for i in range(0, len(data) - FRAME_BYTES + 1, FRAME_BYTES):
            trigger.feed(data[i:i + FRAME_BYTES])
        self.assertTrue(trigger.fired())
        self.assertFalse(trigger.fired())  # reading clears it


@unittest.skipIf(np is None, "numpy not installed")
class EnrollTest(unittest.TestCase):
    def test_enroll_saves_three_takes_and_threshold(self):
        takes = [stream(s, lead=0.3, tail=0.8) for s in (1, 2, 3)]
        lines = []
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "t.npz")
            thr = wake.enroll(FakeMic(takes), path, say=lines.append, take_s=2.0)
            loaded, saved_thr = wake.load_templates(path)
        self.assertEqual(len(loaded), 3)
        self.assertAlmostEqual(saved_thr, thr)
        self.assertIn("Say your wake phrase now (take 2 of 3)", lines)

    def test_enroll_rejects_silent_take(self):
        silent = np.zeros(RATE * 3, dtype=np.int16)
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "t.npz")
            with self.assertRaises(wake.WakeError) as ctx:
                wake.enroll(FakeMic([silent]), path, say=lambda m: None)
            self.assertIn("silent", str(ctx.exception))
            self.assertFalse(os.path.exists(path))


class CliTest(unittest.TestCase):
    def run_main(self, argv):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            return voice_main.main(argv), err.getvalue()

    @unittest.skipIf(np is None, "numpy not installed")
    def test_missing_template_file_exits_2(self):
        code, err = self.run_main(["--wake-word", os.path.join(tempfile.gettempdir(), "no_such_wake.npz")])
        self.assertEqual(code, 2)
        self.assertIn("wake word unavailable", err)

    @unittest.skipIf(np is None, "numpy not installed")
    def test_invalid_template_file_exits_2(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "junk.npz")
            with open(path, "wb") as fh:
                fh.write(b"junk")
            code, err = self.run_main(["--wake-word", path])
        self.assertEqual(code, 2)
        self.assertIn("not a CIPHER wake template", err)


if __name__ == "__main__":
    unittest.main()
