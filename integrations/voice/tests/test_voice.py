import io
import os
import sys
import unittest

from integrations.voice import CipherLink, EchoGuard, LinkDead, State, VoiceLoop, split_sentences
from integrations.voice.__main__ import main
from integrations.voice.real_adapters import AdapterUnavailable, SileroVad
from integrations.voice.text_adapters import AlwaysTrigger, PrintTts, TextMic, TextStt, TextVad

FAKE = os.path.join(os.path.dirname(__file__), "fake_serve.py")


class ScriptedMic:
    """Yields scripted frames; EOFError when exhausted."""
    def __init__(self, frames, eof=False):
        self._f, self._eof = list(frames), eof

    def read_frame(self, timeout):
        if not self._f:
            if self._eof:
                raise EOFError
            return b""
        return self._f.pop(0)


class FakeTts:
    def __init__(self, busy_for=0):
        self.spoken, self.stops, self._busy, self._busy_for = [], 0, 0, busy_for

    def speak(self, s):
        self.spoken.append(s)
        self._busy = self._busy_for

    def stop(self):
        self.stops += 1
        self._busy = 0

    def busy(self):
        if self._busy:
            self._busy -= 1
            return True
        return False


class FakeVad:
    def __init__(self):
        self.raised_seen = []

    def is_speech(self, frame, raised=False):
        self.raised_seen.append(raised)
        return bool(frame)


class FakeLink:
    def __init__(self, replies=()):
        self.sent, self.cancelled, self.replies = [], [], list(replies)

    def send(self, session, text):
        self.sent.append(text)
        return str(len(self.sent))

    def cancel(self, session, req_id):
        self.cancelled.append(req_id)

    def poll(self, timeout=0):
        return self.replies.pop(0) if self.replies else None


class Clock:
    def __init__(self):
        self.t = 100.0

    def __call__(self):
        return self.t


def make_loop(frames, link, tts, clock=None, eof=False, **kw):
    guard = EchoGuard(grace=0.6, clock=clock or Clock())
    return VoiceLoop(ScriptedMic(frames, eof), FakeVad(), TextStt(), tts, link, AlwaysTrigger(), guard=guard, **kw)


class TestChunker(unittest.TestCase):
    def test_sentences_and_markup(self):
        self.assertEqual(split_sentences("Hello **there**. How are you? Fine!\nBye"),
                         ["Hello there.", "How are you?", "Fine!", "Bye"])

    def test_overlong_cut_at_space(self):
        out = split_sentences("word " * 100, max_len=50)
        self.assertTrue(all(len(c) <= 50 for c in out) and len(out) > 1)

    def test_empty(self):
        self.assertEqual(split_sentences("  \n "), [])


class TestEchoGuard(unittest.TestCase):
    def test_grace_period(self):
        c = Clock()
        g = EchoGuard(grace=0.6, clock=c)
        self.assertTrue(g.armed())  # nothing speaking yet
        g.tts_started()
        self.assertFalse(g.armed())
        c.t += 0.7
        self.assertTrue(g.armed())


class TestStateMachine(unittest.TestCase):
    def test_full_turn(self):
        link = FakeLink([{"id": "1", "text": "One. Two.", "status": "ok"}])
        tts = FakeTts()
        states = []
        loop = make_loop([b"hi", b"", b"", b"", b"", b""], link, tts, eof=True, on_state=states.append)
        loop.run()
        self.assertEqual(link.sent, ["hi"])
        self.assertEqual(tts.spoken, ["One.", "Two."])
        self.assertEqual(states[:4], [State.LISTENING, State.THINKING, State.SPEAKING, State.IDLE])

    def test_barge_in_during_speaking_cancels(self):
        link = FakeLink([{"id": "1", "text": "A long. Reply here.", "status": "ok"}])
        tts = FakeTts(busy_for=50)
        clock = Clock()
        loop = make_loop([b"hi", b""], link, tts, clock)
        loop.step(); loop.step()  # utterance sent
        loop.step()               # reply -> SPEAKING
        loop.step()               # first chunk spoken
        self.assertEqual(loop.state, State.SPEAKING)
        clock.t += 1.0            # past the echo grace
        loop.mic._f = [b"stop", b"stop", b""]
        loop.step(); loop.step()  # two speech frames = barge-in
        self.assertEqual(loop.state, State.LISTENING)
        self.assertGreaterEqual(tts.stops, 1)
        self.assertEqual(link.cancelled, [])  # reply already received: nothing in flight
        loop.step()
        self.assertEqual(link.sent, ["hi", "stop stop"])

    def test_barge_in_while_thinking_sends_cancel(self):
        link = FakeLink()
        tts = FakeTts()
        loop = make_loop([b"hi", b"", b"x", b"x", b""], link, tts)
        for _ in range(4):
            loop.step()
        self.assertEqual(link.cancelled, ["1"])
        self.assertEqual(loop.state, State.LISTENING)

    def test_echo_guard_blocks_barge_in_during_grace_and_raises_threshold(self):
        link = FakeLink([{"id": "1", "text": "Long reply. More.", "status": "ok"}])
        tts = FakeTts(busy_for=50)
        loop = make_loop([b"hi", b""], link, tts)
        for _ in range(4):
            loop.step()
        loop.mic._f = [b"echo", b"echo", b"echo"]
        for _ in range(3):
            loop.step()
        self.assertEqual(loop.state, State.SPEAKING)  # grace not over: ignored
        self.assertEqual(tts.stops, 0)
        loop.guard._clock = lambda: 1e9
        loop.mic._f = [b"echo", b"echo"]
        loop.step(); loop.step()
        self.assertEqual(loop.state, State.LISTENING)
        self.assertIn(True, loop.vad.raised_seen)

    def test_cancelled_and_unknown_status_handled(self):
        tts = FakeTts()
        loop = make_loop([b"a", b"", b"", b""], FakeLink([{"id": "1", "status": "cancelled", "text": ""}]), tts, eof=True)
        loop.run()
        self.assertEqual(tts.spoken, [])
        tts2 = FakeTts()
        reply = {"id": "1", "status": "brand_new", "text": "Sorry.", "extra": [1]}
        make_loop([b"a", b"", b"", b"", b""], FakeLink([reply]), tts2, eof=True).run()
        self.assertEqual(tts2.spoken, ["Sorry."])

    def test_dead_link_speaks_fallback(self):
        class Dead(FakeLink):
            def poll(self, timeout=0):
                raise LinkDead("gone")
        tts = FakeTts()
        make_loop([b"a", b"", b"", b""], Dead(), tts, eof=True).run()
        self.assertEqual(tts.spoken, ["One moment please."])


class TestLinkWithFakeCipher(unittest.TestCase):
    def setUp(self):
        self.link = CipherLink([sys.executable, FAKE])
        self.link.start()
        self.addCleanup(self.link.close)

    def test_round_trip(self):
        i = self.link.send("s", "hello")
        self.assertEqual(self.link.poll(5)["text"], "echo hello")
        self.assertEqual(i, "1")

    def test_cancelled_replies_dropped(self):
        i = self.link.send("s", "slow")
        self.link.cancel("s", i)
        j = self.link.send("s", "next")
        msg = self.link.poll(5)
        self.assertEqual((msg["id"], msg["text"]), (j, "echo next"))

    def test_dead_process(self):
        self.link.close()
        with self.assertRaises(LinkDead):
            self.link.send("s", "x")


class TestTextAdaptersAndFallback(unittest.TestCase):
    def test_text_mic_line_then_silence_then_eof(self):
        mic = TextMic(io.StringIO("hello\n:q\n"))
        self.assertEqual(mic.read_frame(2), b"hello")
        self.assertEqual(mic.read_frame(2), b"")
        with self.assertRaises(EOFError):
            mic.read_frame(2)

    def test_real_adapter_missing_dependency_message(self):
        try:
            import torch  # noqa: F401
            self.skipTest("torch installed")
        except ImportError:
            pass
        with self.assertRaises(AdapterUnavailable):
            SileroVad()

    def test_main_falls_back_to_text_mode_end_to_end(self):
        stdin, stdout, stderr = sys.stdin, sys.stdout, sys.stderr
        sys.stdin, sys.stdout, sys.stderr = io.StringIO("hi\n:q\n"), io.StringIO(), io.StringIO()
        try:
            # Wrapper script as "cipher": runs the fake with --serve ignored.
            rc = main(["--cipher", FAKE_EXE, "--text-mode"])
            out, err = sys.stdout.getvalue(), sys.stderr.getvalue()
        finally:
            sys.stdin, sys.stdout, sys.stderr = stdin, stdout, stderr
        self.assertEqual(rc, 0)
        self.assertIn("text mode", err)


class TestReminderPoll(unittest.TestCase):
    def test_idle_poll_speaks_due_reminder(self):
        from integrations.voice.core import DUE_REMINDERS_TEXT
        link = FakeLink([{"id": "1", "status": "ok", "text": "Reminder: call mum."}])
        tts = FakeTts()
        now = [0.0]
        loop = make_loop([b""] * 3, link, tts, reminder_poll_s=15.0, reminder_clock=lambda: now[0])
        loop.step()
        self.assertEqual(link.sent, [])  # not yet due to poll
        now[0] = 16.0
        loop.step()
        self.assertEqual(link.sent, [DUE_REMINDERS_TEXT])
        loop.step()
        self.assertIs(loop.state, State.SPEAKING)

    def test_empty_answer_is_silent_and_poll_off_by_default(self):
        link = FakeLink([{"id": "1", "status": "ok", "text": ""}])
        now = [100.0]
        loop = make_loop([b""] * 3, link, FakeTts(), reminder_poll_s=1.0, reminder_clock=lambda: now[0])
        now[0] = 102.0
        loop.step()
        loop.step()
        self.assertIsNot(loop.state, State.SPEAKING)
        quiet = FakeLink()
        make_loop([b""], quiet, FakeTts()).step()
        self.assertEqual(quiet.sent, [])


FAKE_EXE = sys.executable  # `python --serve` fails fast -> loop must still exit cleanly


if __name__ == "__main__":
    unittest.main()
