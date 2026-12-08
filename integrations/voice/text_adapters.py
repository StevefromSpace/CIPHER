"""Zero-dependency adapters: typed lines act as 'speech', replies are printed. Runs anywhere, incl. CI."""

import queue
import sys
import threading


class TextMic:
    """One typed line = one speech frame, followed by one silence frame (utterance end)."""

    def __init__(self, stream=None):
        self._q: "queue.Queue" = queue.Queue()
        self._silence_next = False
        threading.Thread(target=self._pump, args=(stream or sys.stdin,), daemon=True).start()

    def _pump(self, stream) -> None:
        for line in stream:
            self._q.put(line.rstrip("\r\n"))
        self._q.put(None)

    def read_frame(self, timeout: float) -> bytes:
        if self._silence_next:
            self._silence_next = False
            return b""
        try:
            line = self._q.get(timeout=timeout)
        except queue.Empty:
            return b""
        if line is None or line.strip().lower() in (":q", "quit", "exit"):
            raise EOFError
        if not line.strip():
            return b""
        self._silence_next = True
        return line.encode("utf-8")


class TextVad:
    def is_speech(self, frame: bytes, raised: bool = False) -> bool:
        return bool(frame)


class TextStt:
    def transcribe(self, frames) -> str:
        return " ".join(f.decode("utf-8", "replace") for f in frames)


class PrintTts:
    def __init__(self, out=None):
        self._out = out or sys.stdout

    def speak(self, sentence: str) -> None:
        print(f"CIPHER: {sentence}", file=self._out, flush=True)

    def stop(self) -> None:
        pass

    def busy(self) -> bool:
        return False


class EchoTts:
    """Wraps a real TTS so the reply text is also printed (audio mode)."""

    def __init__(self, inner, out=None):
        self._inner, self._out = inner, out or sys.stdout

    def speak(self, sentence: str) -> None:
        print(f"CIPHER: {sentence}", file=self._out, flush=True)
        self._inner.speak(sentence)

    def __getattr__(self, name):  # stop, busy, last_error
        return getattr(self._inner, name)


class AlwaysTrigger:
    def fired(self) -> bool:
        return True
