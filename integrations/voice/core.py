"""Voice loop: IDLE -> LISTENING -> THINKING -> SPEAKING, with barge-in and an echo guard.

Pluggable interfaces (duck-typed; see the text/real adapter modules):
  Mic.read_frame(timeout) -> bytes   b"" = silence / no data yet; raises EOFError at end of input
  Vad.is_speech(frame, raised) -> bool   `raised` asks for a stricter threshold (TTS is playing)
  Stt.transcribe(frames) -> str
  Tts.speak(sentence) (non-blocking), Tts.stop(), Tts.busy() -> bool
  Speaker.play(audio) / stop() / busy()   used inside Tts adapters that synthesise audio
  Trigger.fired() -> bool   push-to-talk key, or always True
"""

import enum
import re
import time
from typing import Callable, List, Optional

FALLBACK_TEXT = "One moment please."
DUE_REMINDERS_TEXT = "__due_reminders__"  # reserved poll utterance; CIPHER answers with spoken due reminders or ""


class State(enum.Enum):
    IDLE = "idle"
    LISTENING = "listening"
    THINKING = "thinking"
    SPEAKING = "speaking"


_MAX_ERROR_CHARS = 120


def _describe(exc: BaseException) -> str:
    """Exception type and a length-capped message, for status lines shown to the human."""
    return f"{type(exc).__name__}: {str(exc)[:_MAX_ERROR_CHARS]}"


# Whole-utterance stop phrases, compared after lower-casing and dropping punctuation.
STOP_PHRASES = frozenset({"stop", "cancel", "stop talking", "be quiet"})
_NON_WORD = re.compile(r"[^\w\s]")


def is_stop_phrase(text: str) -> bool:
    """True only when the whole utterance is a stop phrase ("stop the music" is not)."""
    return " ".join(_NON_WORD.sub("", text.lower()).split()) in STOP_PHRASES


# STT hallucinations on noise/silence. Compared after lower-casing and dropping punctuation.
NOISE_WORDS = frozenset({"you", "uh", "um", "umm", "hmm", "mm", "ah", "oh", "the", "blank audio", "silence",
                         "music", "noise"})


def is_noise_transcript(text: str) -> bool:
    """True for empty text or text made only of filler/hallucinated words ("you", "uh", "[BLANK_AUDIO]")."""
    words = " ".join(re.sub(r"[^\w\s]|_", " ", text.lower()).split())
    if not words:
        return True
    if words in NOISE_WORDS:
        return True
    return all(w in NOISE_WORDS for w in words.split()) and len(words.split()) <= 3


_SENTENCE_END = re.compile(r"(?<=[.!?…])\s+|\n+")
_MARKUP = re.compile(r"[*`#_>]+")


def split_sentences(text: str, max_len: int = 200) -> List[str]:
    """Split a reply into short speakable chunks (TTS can start on the first one)."""
    out: List[str] = []
    for part in _SENTENCE_END.split(_MARKUP.sub("", text)):
        part = part.strip()
        while len(part) > max_len:  # overlong: cut at the last space before the limit
            cut = part.rfind(" ", 0, max_len)
            cut = cut if cut > 0 else max_len
            out.append(part[:cut].strip())
            part = part[cut:].strip()
        if part:
            out.append(part)
    return out


class EchoGuard:
    """Speaker audio leaking into the mic must not count as a barge-in.

    Headphones are the real fix; this is the software fallback: no barge-in during
    `grace` seconds after each TTS chunk starts, and a raised VAD threshold while speaking.
    """

    def __init__(self, grace: float = 0.6, clock: Callable[[], float] = time.monotonic):
        self.grace = grace
        self._clock = clock
        self._tts_started = float("-inf")

    def tts_started(self) -> None:
        self._tts_started = self._clock()

    def armed(self) -> bool:
        return self._clock() - self._tts_started >= self.grace


class VoiceLoop:
    def __init__(self, mic, vad, stt, tts, link, trigger, *, guard: Optional[EchoGuard] = None,
                 session: str = "voice", poll_s: float = 0.05, end_silence_frames: int = 1,
                 barge_frames: int = 2, min_utterance_frames: int = 0, listen_timeout_frames: int = 400,
                 max_utterance_frames: int = 940,  # ~30 s at 32 ms frames; caps one endless utterance
                 on_state: Optional[Callable[[State], None]] = None, say: Optional[Callable[[str], None]] = None,
                 reminder_poll_s: float = 0.0, reminder_clock: Callable[[], float] = time.monotonic):
        self.mic, self.vad, self.stt, self.tts, self.link, self.trigger = mic, vad, stt, tts, link, trigger
        self.guard = guard or EchoGuard()
        self.session, self.poll_s = session, poll_s
        self.end_silence_frames, self.barge_frames = end_silence_frames, barge_frames
        self.min_utterance_frames = min_utterance_frames
        self.listen_timeout_frames = listen_timeout_frames
        self.max_utterance_frames = max_utterance_frames
        self._on_state = on_state
        self._say = say or (lambda msg: None)  # status messages for the human
        self.state = State.IDLE
        self.done = False
        self._buf: List[bytes] = []
        self._heard = False
        self._silence = 0
        self._waited = 0
        self._hits: List[bytes] = []
        self._pending: Optional[str] = None
        self._chunks: List[str] = []
        self.reminder_poll_s, self._reminder_clock = reminder_poll_s, reminder_clock  # 0 = never poll
        self._reminder_id: Optional[str] = None
        self._reminder_last = reminder_clock()
        self._due: List[str] = []

    def _to(self, state: State) -> None:
        self.state = state
        if self._on_state:
            self._on_state(state)

    def run(self) -> None:
        try:
            while not self.done:
                self.step()
        finally:
            self.tts.stop()

    def step(self) -> None:
        try:
            frame = self.mic.read_frame(self.poll_s)
        except EOFError:
            self.done = True
            return
        if self.reminder_poll_s and self._waiting_for_speech():
            self._reminders()
        if self.state is State.IDLE:
            feed = getattr(self.trigger, "feed", None)  # wake-word triggers listen to the mic
            if feed and frame:
                feed(frame)
            if not self.trigger.fired():
                return
            self._begin_listening()
        if self.state is State.LISTENING:
            self._listen(frame)
        elif self.state is State.THINKING:
            if not self._barge_in_check(frame, speaking=False):
                self._poll_reply()
        elif self.state is State.SPEAKING:
            if not self._barge_in_check(frame, speaking=True):
                self._speak_next()

    # reminders: polled only while nothing is being said or answered, so it never overlaps a request
    def _waiting_for_speech(self) -> bool:
        return self.state is State.IDLE or (self.state is State.LISTENING and not self._heard)

    def _reminders(self) -> None:
        try:
            if self._reminder_id is not None:
                reply = self.link.poll(0)
                if reply is not None and reply.get("id") == self._reminder_id:
                    self._take_reminder(reply)
            elif self._reminder_clock() - self._reminder_last >= self.reminder_poll_s:
                self._reminder_last = self._reminder_clock()
                self._reminder_id = self.link.send(self.session, DUE_REMINDERS_TEXT)
        except Exception as exc:  # a dead link is reported by the normal request path
            self._reminder_id = None
            self._say(f"[reminder poll failed: {_describe(exc)}]")
        if self._due and self._waiting_for_speech() and not self._buf:
            self._start_speaking(self._due.pop(0))

    def _take_reminder(self, reply: dict) -> None:
        self._reminder_id = None
        text = reply.get("text")
        if reply.get("status") == "ok" and isinstance(text, str) and text.strip():
            self._due.append(text)

    # LISTENING
    def _begin_listening(self, first_frames: Optional[List[bytes]] = None) -> None:
        self._buf = list(first_frames or [])
        self._heard = bool(self._buf)
        self._silence = self._waited = 0
        self._to(State.LISTENING)

    def _listen(self, frame: bytes) -> None:
        if frame and self.vad.is_speech(frame, False):
            self._buf.append(frame)
            self._heard, self._silence = True, 0
            if len(self._buf) >= self.max_utterance_frames:
                self._finish_utterance()
        elif self._heard:
            self._silence += 1
            if self._silence >= self.end_silence_frames:
                self._finish_utterance()
        else:
            self._waited += 1
            if self._waited >= self.listen_timeout_frames:
                self._to(State.IDLE)

    def _finish_utterance(self) -> None:
        frames, self._buf, self._heard = self._buf, [], False
        if len(frames) < self.min_utterance_frames:
            self._say(f"[ignored: only {len(frames)} frames of speech]")
            self._to(State.IDLE)
            return
        try:
            text = self.stt.transcribe(frames).strip()
        except Exception as exc:  # STT is a plug-in; never kill the loop
            self._say(f"[stt failed: {_describe(exc)}]")
            text = ""
        self._say(f"[heard: {text!r}]" if text else f"[heard nothing from {len(frames)} frames]")
        if is_noise_transcript(text) and not is_stop_phrase(text):
            if text:
                self._say(f"[ignored noise-like transcript: {text!r}]")
            self._to(State.IDLE)
            return
        if is_stop_phrase(text):  # fast path: never reaches the model
            self._stop_now()
            self._to(State.IDLE)
            return
        try:
            self._pending = self.link.send(self.session, text)
        except Exception as exc:
            self._say(f"[cipher unavailable: {_describe(exc)}]")
            self._start_speaking(FALLBACK_TEXT)
            return
        self._to(State.THINKING)

    # THINKING
    def _poll_reply(self) -> None:
        try:
            reply = self.link.poll(0)
        except Exception as exc:
            self._pending = None
            self._say(f"[cipher unavailable: {_describe(exc)}]")
            self._start_speaking(FALLBACK_TEXT)
            return
        if reply is not None and reply.get("id") == self._reminder_id:
            self._take_reminder(reply)  # arrived while a request was in flight; spoken once idle
            return
        if reply is None or reply.get("id") != self._pending:
            return
        self._pending = None
        status, text = reply.get("status"), reply.get("text")
        self._say(f"[reply status: {status}]")
        if status == "cancelled":
            self._to(State.IDLE)
            return
        # Any non-ok or unknown status still carries a speakable `text`; unknown fields are ignored.
        self._start_speaking(text if isinstance(text, str) and text.strip() else FALLBACK_TEXT)

    # SPEAKING
    def _start_speaking(self, text: str) -> None:
        self._chunks = split_sentences(text) or [FALLBACK_TEXT]
        self._hits = []
        self._to(State.SPEAKING)

    def _speak_next(self) -> None:
        if self.tts.busy():
            return
        if not self._chunks:
            self._to(State.IDLE)
            return
        self.tts.speak(self._chunks.pop(0))
        self.guard.tts_started()

    def _stop_now(self) -> None:
        self.tts.stop()
        if self._pending is not None:
            try:
                self.link.cancel(self.session, self._pending)
            except Exception as exc:
                self._say(f"[cancel failed: {_describe(exc)}]")
            self._pending = None
        self._chunks = []

    # barge-in (THINKING and SPEAKING)
    def _barge_in_check(self, frame: bytes, speaking: bool) -> bool:
        if speaking and not self.guard.armed():
            self._hits = []
            return False
        if frame and self.vad.is_speech(frame, speaking):
            self._hits.append(frame)
        else:
            self._hits = []
        if len(self._hits) < self.barge_frames:
            return False
        self._stop_now()
        hits, self._hits = self._hits, []
        self._begin_listening(hits)  # keep the interrupting speech as the start of the next utterance
        return True
