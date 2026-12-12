"""OPTIONAL real audio adapters. NOT installed by CIPHER; every third-party import is lazy.

UNTESTED PROTOTYPE CODE: these need audio hardware / models and are not exercised in CI.
Each constructor raises AdapterUnavailable with a clear message if its dependency is missing.
"""

import inspect
import os
import shutil
import subprocess
import sys
import threading
from typing import List, Optional

RATE = 16000
FRAME = 512  # samples per frame (32 ms), the size silero-vad expects at 16 kHz


class AdapterUnavailable(Exception):
    pass


def _powershell_exe() -> str:
    """Absolute Windows PowerShell path so a planted powershell.exe in cwd/PATH is never run."""
    if sys.platform != "win32":
        return "powershell"
    return os.path.join(os.environ.get("SystemRoot", r"C:\Windows"), "System32", "WindowsPowerShell", "v1.0", "powershell.exe")


def _resolve_piper() -> str:
    """Resolve piper via PATH, rejecting a binary found in the current working directory."""
    found = shutil.which("piper")
    if not found:
        raise AdapterUnavailable("piper executable not found on PATH")
    if os.path.normcase(os.path.dirname(os.path.abspath(found))) == os.path.normcase(os.getcwd()):
        raise AdapterUnavailable(f"refusing piper found in the current directory: {found}")
    return found


def _need(module: str, pip_name: str):
    try:
        return __import__(module)
    except ImportError as exc:
        raise AdapterUnavailable(f"{pip_name} is not installed (optional: pip install {pip_name})") from exc


def list_input_devices():
    """[(index, name)] of recording devices under the default input's audio API (Windows lists each device
    once per API); empty if sounddevice is missing or fails."""
    try:
        sd = _need("sounddevice", "sounddevice")
        api = sd.query_devices(kind="input")["hostapi"]
        return [(i, d["name"]) for i, d in enumerate(sd.query_devices())
                if d["max_input_channels"] > 0 and d["hostapi"] == api]
    except Exception:
        return []


class SoundDeviceMic:
    def __init__(self, device=None):
        """device: None = Windows default input; an int index or a name substring (sounddevice rules)."""
        import queue
        sd = _need("sounddevice", "sounddevice")
        self._q: "queue.Queue" = queue.Queue()
        try:
            self._stream = sd.RawInputStream(samplerate=RATE, blocksize=FRAME, channels=1, dtype="int16", device=device,
                                             callback=lambda data, *_: self._q.put(bytes(data)))
            self._stream.start()
        except Exception as exc:  # no input device, permission denied, ...
            raise AdapterUnavailable(f"microphone unavailable: {exc}") from exc
        self._empty = queue.Empty

    def read_frame(self, timeout: float) -> bytes:
        try:
            return self._q.get(timeout=timeout)
        except self._empty:
            return b""


class SileroVad:
    def __init__(self, threshold: float = 0.5, raised_threshold: float = 0.85):
        self._np = _need("numpy", "numpy")
        self._torch = _need("torch", "torch")
        silero = _need("silero_vad", "silero-vad")
        self._model = silero.load_silero_vad()
        self._lo, self._hi = threshold, raised_threshold

    def is_speech(self, frame: bytes, raised: bool = False) -> bool:
        if len(frame) != FRAME * 2:
            return False
        pcm = self._np.frombuffer(frame, dtype=self._np.int16).astype(self._np.float32) / 32768.0
        with self._torch.no_grad():  # inference only; silences the requires_grad UserWarning
            prob = float(self._model(self._torch.from_numpy(pcm), RATE))
        return prob >= (self._hi if raised else self._lo)


class EnergyVad:
    """No-model fallback VAD: RMS above an adaptive noise floor. Needs only numpy.
    shortcut: crude (loud noise counts as speech, whispers can be missed); use SileroVad where torch installs."""

    def __init__(self, factor: float = 3.0, raised_factor: float = 6.0, min_rms: float = 300.0):
        self._np = _need("numpy", "numpy")
        self._f, self._hi, self._min = factor, raised_factor, min_rms
        self._floor = min_rms / 2

    def is_speech(self, frame: bytes, raised: bool = False) -> bool:
        if len(frame) != FRAME * 2:
            return False
        pcm = self._np.frombuffer(frame, dtype=self._np.int16).astype(self._np.float32)
        rms = float(self._np.sqrt(self._np.mean(pcm * pcm)))
        loud = rms >= max(self._min, self._floor * (self._hi if raised else self._f))
        if not loud:  # only quiet frames update the floor, so speech never raises it
            self._floor = 0.95 * self._floor + 0.05 * rms
        return loud


class FasterWhisperStt:
    def __init__(self, model: str = "small.en", hotwords: Optional[str] = None, vad_filter: bool = False):
        """`model` is a faster-whisper model name (downloaded on first use) or a local model directory.
        `hotwords` (space-separated terms) and `vad_filter` are passed only if this faster-whisper accepts them.
        Hotwords without vad_filter can make Whisper invent the word in noise, so hotwords imply vad_filter."""
        self._last_error: Optional[str] = None
        self._hotwords, self._vad_filter = hotwords, vad_filter or bool(hotwords)
        self._np = _need("numpy", "numpy")
        fw = _need("faster_whisper", "faster-whisper")
        print(f"[voice] loading STT model {model} (first use may download it from the internet)", file=sys.stderr)
        self._model = fw.WhisperModel(model, device="cpu", compute_type="int8")

    def transcribe(self, frames: List[bytes]) -> str:
        pcm = self._np.frombuffer(b"".join(frames), dtype=self._np.int16).astype(self._np.float32) / 32768.0
        try:
            segments, _ = self._model.transcribe(pcm, language="en", **self._extra_kwargs())
            return " ".join(s.text.strip() for s in segments)
        except Exception as exc:
            self._last_error = f"{type(exc).__name__}: {str(exc)[:120]}"
            raise

    def _extra_kwargs(self) -> dict:
        try:
            accepted = inspect.signature(self._model.transcribe).parameters
        except (TypeError, ValueError):
            return {}
        extra = {}
        if self._hotwords and "hotwords" in accepted:
            extra["hotwords"] = self._hotwords
        if self._vad_filter and "vad_filter" in accepted:
            extra["vad_filter"] = True
        return extra

    def last_error(self) -> Optional[str]:
        return self._last_error


class SapiTts:
    """Windows System.Speech via PowerShell: zero install. Text goes over stdin, never into the command line."""

    _SCRIPT = ("Add-Type -AssemblyName System.Speech; "
               "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
               "$s.Speak([Console]::In.ReadToEnd())")

    def __init__(self):
        if sys.platform != "win32":
            raise AdapterUnavailable("SAPI TTS is Windows-only")
        self._proc: Optional[subprocess.Popen] = None
        self._last_error: Optional[str] = None

    def last_error(self) -> Optional[str]:
        return self._last_error

    def speak(self, sentence: str) -> None:
        try:
            self._proc = subprocess.Popen(
                [_powershell_exe(), "-NoProfile", "-NonInteractive", "-Command", self._SCRIPT],
                stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, text=True)
            self._proc.stdin.write(sentence)
            self._proc.stdin.close()
        except OSError as exc:
            self._last_error = f"OSError: {exc}"
            raise AdapterUnavailable(f"powershell unavailable: {exc}") from exc

    def stop(self) -> None:
        if self._proc is not None and self._proc.poll() is None:
            self._proc.kill()
        self._proc = None

    def busy(self) -> bool:
        return self._proc is not None and self._proc.poll() is None


class PiperTts:
    """Piper CLI (`piper --model <onnx> --output-raw`) piped to sounddevice. kokoro-onnx is NOT built."""

    def __init__(self, model_path: str, rate: int = 22050):
        self._sd = _need("sounddevice", "sounddevice")
        self._model, self._rate = model_path, rate
        self._proc: Optional[subprocess.Popen] = None
        self._thread: Optional[threading.Thread] = None
        self._last_error: Optional[str] = None
        self._exe = _resolve_piper()
        try:
            subprocess.run([self._exe, "--help"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
        except OSError as exc:
            raise AdapterUnavailable(f"piper executable not runnable: {exc}") from exc

    def last_error(self) -> Optional[str]:
        return self._last_error

    def speak(self, sentence: str) -> None:
        proc = subprocess.Popen([self._exe, "--model", self._model, "--output-raw"], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self._proc = proc

        def run() -> None:
            try:
                audio = proc.communicate(sentence.encode("utf-8"))[0]
                if self._proc is proc and not audio and proc.returncode:
                    self._last_error = f"piper exited with code {proc.returncode}"
                if self._proc is proc and audio:
                    with self._sd.RawOutputStream(samplerate=self._rate, channels=1, dtype="int16") as out:
                        for i in range(0, len(audio), 4096):
                            if self._proc is not proc:
                                return
                            out.write(audio[i:i + 4096])
            except Exception as exc:  # playback thread must not die silently
                self._last_error = f"{type(exc).__name__}: {str(exc)[:120]}"
            if self._proc is proc:
                self._proc = None

        self._thread = threading.Thread(target=run, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        proc, self._proc = self._proc, None
        if proc is not None and proc.poll() is None:
            proc.kill()

    def busy(self) -> bool:
        return self._proc is not None


class EnterKeyTrigger:
    """Push-to-talk: pressing Enter in the terminal starts one listening turn."""

    def __init__(self):
        self._event = threading.Event()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self) -> None:
        for _ in sys.stdin:
            self._event.set()

    def fired(self) -> bool:
        was = self._event.is_set()
        self._event.clear()
        return was


WAKE_CHUNK = 1280  # samples (80 ms at 16 kHz): the chunk size openWakeWord expects


def make_wake_predict(name: str):
    """Load an openWakeWord model; return predict(int16 numpy chunk) -> best score. `name` is a pretrained
    name (e.g. hey_jarvis) or a path to a custom .onnx model."""
    try:
        from openwakeword.model import Model
    except ImportError as exc:
        raise AdapterUnavailable("openwakeword is not installed (optional: pip install openwakeword)") from exc
    model = Model(wakeword_models=[name], inference_framework="onnx")
    return lambda chunk: max(model.predict(chunk).values(), default=0.0)


class WakeWordTrigger:
    """Fires when the wake word scores >= threshold. Fed mic frames via feed(); fired() reports and clears.
    predict is injected (see make_wake_predict) so tests need no model."""

    def __init__(self, predict, threshold: float = 0.5):
        self._predict, self._threshold = predict, threshold
        self._buf = b""
        self._fired = False

    def feed(self, frame: bytes) -> None:
        import numpy as np
        self._buf += frame
        size = WAKE_CHUNK * 2
        while len(self._buf) >= size:
            chunk, self._buf = self._buf[:size], self._buf[size:]
            if self._predict(np.frombuffer(chunk, dtype=np.int16)) >= self._threshold:
                self._fired, self._buf = True, b""
                return

    def fired(self) -> bool:
        was, self._fired = self._fired, False
        return was
