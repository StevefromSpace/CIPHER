import types
import unittest
from unittest import mock

from integrations.voice import doctor, real_adapters
from integrations.voice.core import State
from integrations.voice.tests.test_voice import FakeLink, FakeTts, make_loop


class MaxUtteranceTest(unittest.TestCase):
    def test_continuous_speech_is_cut_at_ceiling(self):
        link = FakeLink()
        loop = make_loop([b"x"] * 10, link, FakeTts(), max_utterance_frames=3)
        for _ in range(3):
            loop.step()
        self.assertEqual(link.sent, ["x x x"])
        self.assertIs(loop.state, State.THINKING)

    def test_default_ceiling_does_not_cut_short_speech(self):
        link = FakeLink()
        loop = make_loop([b"x"] * 5, link, FakeTts())
        for _ in range(5):
            loop.step()
        self.assertEqual(link.sent, [])


class FakeNp:
    int16 = float32 = None

    class _Arr:
        def astype(self, t):
            return self

        def __truediv__(self, o):
            return self

    def frombuffer(self, b, dtype=None):
        return self._Arr()


def make_stt(transcribe, **kw):
    fw = types.SimpleNamespace(WhisperModel=lambda *a, **k: types.SimpleNamespace(transcribe=transcribe))
    with mock.patch.object(real_adapters, "_need", side_effect=lambda m, p: FakeNp() if m == "numpy" else fw):
        with mock.patch("sys.stderr"):
            return real_adapters.FasterWhisperStt("tiny.en", **kw)


class SttOptionsTest(unittest.TestCase):
    def test_hotwords_and_vad_passed_when_supported(self):
        seen = {}

        def tr(audio, language=None, hotwords=None, vad_filter=False):
            seen.update(hotwords=hotwords, vad=vad_filter)
            return [], None
        make_stt(tr, hotwords="CIPHER Synora", vad_filter=True).transcribe([b"ab"])
        self.assertEqual(seen, {"hotwords": "CIPHER Synora", "vad": True})

    def test_options_dropped_when_signature_lacks_them(self):
        def tr(audio, language=None):
            return [], None
        self.assertEqual(make_stt(tr, hotwords="CIPHER", vad_filter=True).transcribe([b"ab"]), "")

    def test_failure_is_recorded_and_reraised(self):
        def tr(audio, language=None):
            raise RuntimeError("boom")
        stt = make_stt(tr)
        self.assertIsNone(stt.last_error())
        with self.assertRaises(RuntimeError):
            stt.transcribe([b"ab"])
        self.assertIn("boom", stt.last_error())


class DoctorErrorsTest(unittest.TestCase):
    def test_reports_adapter_errors_and_clean_state(self):
        bad = types.SimpleNamespace(last_error=lambda: "RuntimeError: boom")
        ok = types.SimpleNamespace(last_error=lambda: None)
        lines = doctor.check_adapter_errors({"STT": bad, "TTS": ok})
        self.assertEqual(lines[0], (False, "MISSING  STT last error: RuntimeError: boom"))
        self.assertEqual(lines[1], (True, "PASS  TTS no errors"))

    def test_adapter_without_last_error_is_skipped(self):
        self.assertEqual(doctor.check_adapter_errors({"STT": object()}), [])


if __name__ == "__main__":
    unittest.main()


class EchoTtsTest(unittest.TestCase):
    def test_prints_each_sentence_and_delegates(self):
        import io
        from integrations.voice.text_adapters import EchoTts
        inner, out = FakeTts(), io.StringIO()
        tts = EchoTts(inner, out)
        tts.speak("Hello there.")
        self.assertEqual(inner.spoken, ["Hello there."])
        self.assertEqual(out.getvalue(), "CIPHER: Hello there." + chr(10))
        tts.stop()
        self.assertEqual(inner.stops, 1)
        self.assertFalse(tts.busy())
