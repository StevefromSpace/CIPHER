import io
import struct
import unittest

from integrations.voice import selftest
from integrations.voice.__main__ import DEFAULT_STT_MODEL, PTT_BARGE_FRAMES, make_safe_stream
from integrations.voice.core import State, is_noise_transcript
from integrations.voice.tests.test_voice import FakeLink, FakeTts, make_loop


class NoiseTranscriptTest(unittest.TestCase):
    def test_filler_and_empty_are_noise(self):
        for text in ("", "  ", "you", "You.", "uh", "Um,", "the", "the.", "you you", "[BLANK_AUDIO]", "(silence)"):
            self.assertTrue(is_noise_transcript(text), text)

    def test_real_speech_is_kept(self):
        for text in ("stop", "what time is it", "you are late", "the weather"):
            self.assertFalse(is_noise_transcript(text), text)


class NoiseFilterInLoopTest(unittest.TestCase):
    def test_filler_is_not_sent_to_cipher(self):
        link = FakeLink()
        said = []
        loop = make_loop([b"you", b""], link, FakeTts(), say=said.append)
        loop.step(); loop.step()
        self.assertEqual(link.sent, [])
        self.assertIs(loop.state, State.IDLE)
        self.assertTrue(any("ignored" in m for m in said))

    def test_too_short_utterance_is_ignored(self):
        link = FakeLink()
        loop = make_loop([b"what", b""], link, FakeTts(), min_utterance_frames=3)
        loop.step(); loop.step()
        self.assertEqual(link.sent, [])

    def test_long_enough_utterance_is_sent(self):
        link = FakeLink()
        loop = make_loop([b"what", b"time", b"now", b""], link, FakeTts(), min_utterance_frames=3)
        for _ in range(4):
            loop.step()
        self.assertEqual(link.sent, ["what time now"])


class BargeThresholdTest(unittest.TestCase):
    def test_short_noise_while_thinking_does_not_cancel_reply(self):
        link = FakeLink([{"id": "1", "text": "Real answer.", "status": "ok"}])
        tts = FakeTts()
        loop = make_loop([b"hi", b"", b"x", b"x", b"", b""], link, tts, barge_frames=4)
        for _ in range(6):
            loop.step()
        self.assertEqual(link.cancelled, [])
        self.assertEqual(tts.spoken, ["Real answer."])

    def test_sustained_speech_while_thinking_still_barges_in(self):
        link = FakeLink()
        loop = make_loop([b"hi", b"", b"x", b"x", b"x", b"x"], link, FakeTts(), barge_frames=4)
        for _ in range(6):
            loop.step()
        self.assertEqual(link.cancelled, ["1"])
        self.assertIs(loop.state, State.LISTENING)

    def test_ptt_default_is_longer_than_two_frames(self):
        self.assertGreater(PTT_BARGE_FRAMES, 2)


class MainDefaultsTest(unittest.TestCase):
    def test_default_stt_model_is_small_en(self):
        self.assertEqual(DEFAULT_STT_MODEL, "small.en")

    def test_safe_stream_survives_unencodable_text(self):
        raw = io.BytesIO()
        stream = io.TextIOWrapper(raw, encoding="cp1252", errors="strict")
        safe = make_safe_stream(stream)
        safe.write("café ✓ न")
        safe.flush()
        self.assertIn(b"caf", raw.getvalue())


class FakeMic:
    def __init__(self, frames):
        self._f = list(frames)

    def read_frame(self, timeout):
        return self._f.pop(0) if self._f else b""


class FakeStt:
    def __init__(self, text="hello there"):
        self.text, self.got = text, None

    def transcribe(self, frames):
        self.got = frames
        return self.text


def pcm(*samples):
    return struct.pack(f"<{len(samples)}h", *samples)


class SelftestTest(unittest.TestCase):
    def test_reports_peak_and_transcript(self):
        out = []
        stt = FakeStt()
        rc = selftest.run_selftest(FakeMic([pcm(0, 1000, -16384), pcm(5, 6)]), stt, frames=2, write=out.append)
        text = "\n".join(out)
        self.assertEqual(rc, 0)
        self.assertIn("peak 50%", text)
        self.assertIn("hello there", text)
        self.assertEqual(len(stt.got), 2)

    def test_silent_mic_is_flagged(self):
        out = []
        rc = selftest.run_selftest(FakeMic([pcm(0, 0)] * 2), FakeStt(""), frames=2, write=out.append)
        self.assertEqual(rc, 1)
        self.assertIn("no signal", "\n".join(out))

    def test_silent_mic_lists_devices_to_try(self):
        out = []
        selftest.run_selftest(FakeMic([pcm(0, 0)]), FakeStt(""), frames=1, write=out.append,
                              devices=[(1, "Microphone Array"), (2, "Headset")])
        text = "\n".join(out)
        self.assertIn("input device 2: Headset", text)
        self.assertIn("--mic-device", text)

    def test_mic_device_argument_parses_index_or_name(self):
        from integrations.voice.__main__ import _mic_device
        self.assertEqual(_mic_device("2"), 2)
        self.assertEqual(_mic_device("Headset"), "Headset")

    def test_stt_failure_is_reported_not_raised(self):
        class Boom:
            def transcribe(self, frames):
                raise RuntimeError("model missing")
        out = []
        rc = selftest.run_selftest(FakeMic([pcm(100, 200)]), Boom(), frames=1, write=out.append)
        self.assertEqual(rc, 1)
        self.assertIn("model missing", "\n".join(out))


if __name__ == "__main__":
    unittest.main()
