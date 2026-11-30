import unittest

from integrations.voice.core import State, is_stop_phrase
from integrations.voice.tests.test_voice import FakeLink, FakeTts, make_loop


class IsStopPhraseTest(unittest.TestCase):
    def test_exact_phrases_ignore_case_and_punctuation(self):
        for text in ("stop", "Stop.", "  CANCEL!  ", "stop talking", "Stop, talking.", "be quiet"):
            self.assertTrue(is_stop_phrase(text), text)

    def test_never_a_substring_match(self):
        for text in ("stop the music at 5", "please stop", "don't stop", "cancel my order", "", "..."):
            self.assertFalse(is_stop_phrase(text), text)


class StopFastPathTest(unittest.TestCase):
    def run_utterance(self, frames, tts, link):
        frames = list(frames) + [b""]
        loop = make_loop(frames, link, tts)
        for _ in range(len(frames)):
            loop.step()
        return loop

    def test_stop_is_not_forwarded_and_stops_tts(self):
        link, tts = FakeLink(), FakeTts()
        loop = self.run_utterance([b"Stop."], tts, link)
        self.assertEqual(link.sent, [])
        self.assertEqual(tts.stops, 1)
        self.assertIs(loop.state, State.IDLE)

    def test_pending_request_is_cancelled(self):
        link, tts = FakeLink(), FakeTts()
        loop = make_loop([b"cancel", b""], link, tts)
        loop._pending = "7"
        loop.step()
        loop.step()
        self.assertEqual(link.cancelled, ["7"])
        self.assertIsNone(loop._pending)

    def test_ordinary_utterance_still_forwarded(self):
        link = FakeLink()
        self.run_utterance([b"stop the music at 5"], FakeTts(), link)
        self.assertEqual(link.sent, ["stop the music at 5"])


if __name__ == "__main__":
    unittest.main()
