import argparse
import contextlib
import io
import unittest
from unittest import mock

from integrations.voice import __main__ as voice_main
from integrations.voice.doctor import check_wake_word
from integrations.voice.real_adapters import WAKE_CHUNK, WakeWordTrigger, make_wake_predict

FRAME = 512
FRAME_BYTES = FRAME * 2


class ScriptedScorer:
    def __init__(self, scores):
        self.scores, self.chunk_lengths = list(scores), []

    def __call__(self, chunk):
        self.chunk_lengths.append(len(chunk))
        return self.scores.pop(0) if self.scores else 0.0


def feed_frames(trigger, count):
    for _ in range(count):
        trigger.feed(b"\x01\x00" * FRAME)


class WakeWordTriggerTest(unittest.TestCase):
    def test_buffers_512_sample_frames_into_1280_sample_chunks(self):
        scorer = ScriptedScorer([])
        trigger = WakeWordTrigger(scorer)
        feed_frames(trigger, 4)  # 2048 samples: one chunk, 768 left over
        self.assertEqual(scorer.chunk_lengths, [WAKE_CHUNK])
        feed_frames(trigger, 1)  # 2560 samples: second chunk
        self.assertEqual(scorer.chunk_lengths, [WAKE_CHUNK, WAKE_CHUNK])

    def test_fires_at_threshold(self):
        trigger = WakeWordTrigger(ScriptedScorer([0.5]), threshold=0.5)
        feed_frames(trigger, 3)
        self.assertTrue(trigger.fired())

    def test_does_not_fire_below_threshold(self):
        trigger = WakeWordTrigger(ScriptedScorer([0.49, 0.1]), threshold=0.5)
        feed_frames(trigger, 6)
        self.assertFalse(trigger.fired())

    def test_fired_clears_and_buffer_resets_after_fire(self):
        scorer = ScriptedScorer([0.9])
        trigger = WakeWordTrigger(scorer)
        feed_frames(trigger, 3)  # 1536 samples: chunk scored, 256 would be left over
        self.assertTrue(trigger.fired())
        self.assertFalse(trigger.fired())
        feed_frames(trigger, 2)  # 1024 samples: below one chunk only if leftover was dropped
        self.assertEqual(len(scorer.chunk_lengths), 1)

    def test_empty_frame_is_ignored(self):
        scorer = ScriptedScorer([])
        trigger = WakeWordTrigger(scorer)
        trigger.feed(b"")
        self.assertEqual(scorer.chunk_lengths, [])


class MissingPackageTest(unittest.TestCase):
    def test_predict_factory_says_pip_install(self):
        from integrations.voice.real_adapters import AdapterUnavailable
        with mock.patch.dict("sys.modules", {"openwakeword": None, "openwakeword.model": None}):
            with self.assertRaises(AdapterUnavailable) as ctx:
                make_wake_predict("hey_jarvis")
        self.assertIn("pip install openwakeword", str(ctx.exception))

    def test_main_exits_2_with_message_and_no_traceback(self):
        err = io.StringIO()
        with mock.patch.dict("sys.modules", {"openwakeword": None, "openwakeword.model": None}), \
                contextlib.redirect_stderr(err), \
                mock.patch.object(voice_main, "make_safe_stream"), \
                mock.patch("os.path.isfile", return_value=True):
            code = voice_main.main(["--cipher", "x.exe", "--wake-word", "hey_jarvis"])
        self.assertEqual(code, 2)
        self.assertIn("pip install openwakeword", err.getvalue())
        self.assertNotIn("Traceback", err.getvalue())


class DoctorWakeWordTest(unittest.TestCase):
    def test_silent_when_flag_unused(self):
        self.assertIsNone(check_wake_word(None, find_spec=lambda name: None))

    def test_missing_when_used(self):
        passed, line = check_wake_word("hey_jarvis", find_spec=lambda name: None)
        self.assertFalse(passed)
        self.assertIn("pip install openwakeword", line)

    def test_pass_when_importable(self):
        self.assertTrue(check_wake_word("hey_jarvis", find_spec=lambda name: object())[0])


class LoopIntegrationTest(unittest.TestCase):
    def test_idle_loop_feeds_trigger_and_starts_listening_on_fire(self):
        from integrations.voice.core import State
        from integrations.voice.tests.test_voice import FakeLink, FakeTts, make_loop
        trigger = WakeWordTrigger(ScriptedScorer([0.0, 0.9]))
        frames = [b"\x01\x00" * FRAME] * 6
        loop = make_loop(frames, FakeLink(), FakeTts())
        loop.trigger = trigger
        for _ in range(3):
            loop.step()
        self.assertIs(loop.state, State.IDLE)  # 1536 samples: first chunk scored 0.0
        for _ in range(2):
            loop.step()
        self.assertIs(loop.state, State.LISTENING)


if __name__ == "__main__":
    unittest.main()
