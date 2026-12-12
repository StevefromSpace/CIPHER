"""python -m integrations.voice --cipher <exe> [--config <cipher.conf>] [--text-mode] [--wake]"""

import argparse
import os
import sys

from .core import State, VoiceLoop
from .doctor import check_adapter_errors
from .wake import WakeError, WakeDetector, WakeWordTrigger, enroll, load_templates
from .link import CipherLink, LinkDead, conf_cwd
from .text_adapters import AlwaysTrigger, EchoTts, PrintTts, TextMic, TextStt, TextVad


DEFAULT_STT_MODEL = "small.en"  # tiny/base mishear short commands
MIN_UTTERANCE_FRAMES = 6  # ~190 ms of speech; shorter blips are clicks/breaths, not commands
REMINDER_POLL_S = 15.0   # idle poll for due reminders
PTT_BARGE_FRAMES = 8      # ~250 ms of sustained speech before push-to-talk interrupts a reply


def make_safe_stream(stream):
    """Re-wrap a text stream so unencodable characters become '?' instead of raising (cp1252 consoles)."""
    try:
        stream.reconfigure(errors="replace")
    except (AttributeError, ValueError):
        pass
    return stream


def _mic_device(value: str):
    """'2' -> 2 (device index); anything else is a name part, matched by sounddevice."""
    return int(value) if value.strip().isdigit() else value


def build_real(args):
    """Returns (mic, vad, stt, tts, trigger); raises AdapterUnavailable if mic/VAD/STT can't be built."""
    from . import real_adapters as ra
    mic = ra.SoundDeviceMic(getattr(args, "mic_device", None))
    try:
        vad = ra.SileroVad()
    except ra.AdapterUnavailable:
        vad = ra.EnergyVad()  # torch/silero often has no wheel for new Python versions
    stt = ra.FasterWhisperStt(args.stt_model)
    tts = None
    for make in ((lambda: ra.PiperTts(args.piper_model)) if args.piper_model else None, ra.SapiTts):
        if make is None:
            continue
        try:
            tts = make()
            break
        except ra.AdapterUnavailable as exc:
            print(f"[voice] TTS unavailable ({exc}); trying next option", file=sys.stderr)
    if tts is None:
        print("[voice] no speech output available; replies will be printed", file=sys.stderr)
        tts = PrintTts()
    else:
        tts = EchoTts(tts)
    if getattr(args, "wake_detector", None):
        trigger = WakeWordTrigger(args.wake_detector)
    else:
        trigger = ra.EnterKeyTrigger() if args.wake else AlwaysTrigger()
    return mic, vad, stt, tts, trigger


def _existing_file_path(p: argparse.ArgumentParser, flag: str, value: str) -> str:
    """Reject values that look like flags or do not name an existing file; return an absolute path."""
    if value.startswith("-"):
        p.error(f"{flag} value {value!r} looks like an option, not a file path")
    if not os.path.isfile(value):
        p.error(f"{flag} file not found: {value}")
    return os.path.abspath(value)


def report_adapter_errors(stt, tts, write=print) -> None:
    """Print each STT/TTS adapter's last_error() once, only when it has one."""
    for passed, line in check_adapter_errors({"STT": stt, "TTS": tts}):
        if not passed:
            write(f"[voice] {line}")


def _enroll_wake(args) -> int:
    from . import real_adapters as ra
    try:
        enroll(ra.SoundDeviceMic(args.mic_device), args.enroll_wake, say=lambda m: print(m, file=sys.stderr))
    except (WakeError, ra.AdapterUnavailable, OSError) as exc:
        print(f"[voice] wake enrollment failed: {exc}", file=sys.stderr)
        return 2
    return 0


def main(argv=None) -> int:
    p = argparse.ArgumentParser(prog="python -m integrations.voice")
    p.add_argument("--cipher", help="path to the cipher executable")
    p.add_argument("--config", help="path to a file named exactly cipher.conf; cipher runs in its folder and reads it from there")
    p.add_argument("--stt-model", default=DEFAULT_STT_MODEL,
                   help="faster-whisper model name (downloaded on first use) or a local model directory")
    p.add_argument("--text-mode", action="store_true", help="typed input, printed output; no audio libraries")
    p.add_argument("--wake", action="store_true",
                   help="push-to-talk: press Enter, then speak (real audio mode). Not a wake word")
    p.add_argument("--wake-word", metavar="PATH",
                   help="optional wake word: an enrolled template file made by --enroll-wake (CIPHER's own detector, "
                        "needs numpy). Push-to-talk (--wake) stays the default")
    p.add_argument("--enroll-wake", metavar="PATH",
                   help="record 3 takes of your wake phrase from the mic, save them to PATH, then exit")
    p.add_argument("--wake-threshold", type=float,
                   help="override the matching distance stored at enrollment (lower = stricter)")
    p.add_argument("--selftest", action="store_true",
                   help="record 3 s from the mic, print the peak level and what STT heard, then exit")
    p.add_argument("--piper-model", help="path to a Piper .onnx voice (optional)")
    p.add_argument("--mic-device", type=_mic_device,
                   help="input device index or name part (default: Windows default input); --selftest lists them")
    args = p.parse_args(argv)
    for stream in (sys.stdout, sys.stderr):
        make_safe_stream(stream)
    if args.piper_model:
        args.piper_model = _existing_file_path(p, "--piper-model", args.piper_model)
    if args.config:
        args.config = _existing_file_path(p, "--config", args.config)
        if os.path.basename(args.config).lower() != "cipher.conf":
            p.error("--config file must be named cipher.conf")
    if args.cipher:
        args.cipher = _existing_file_path(p, "--cipher", args.cipher)

    if args.enroll_wake:
        return _enroll_wake(args)
    args.wake_detector = None
    if args.wake_word and not args.text_mode and not args.selftest:
        try:
            templates, threshold = load_templates(args.wake_word)
            args.wake_detector = WakeDetector(templates, args.wake_threshold if args.wake_threshold is not None else threshold)
        except WakeError as exc:
            print(f"[voice] wake word unavailable: {exc}", file=sys.stderr)
            return 2

    if args.selftest:
        from .selftest import run_selftest
        try:
            mic, _vad, stt, _tts, _trigger = build_real(args)
        except Exception as exc:
            print(f"[voice] selftest cannot start: {exc}", file=sys.stderr)
            return 2
        from .real_adapters import list_input_devices
        return run_selftest(mic, stt, write=lambda m: print(m, file=sys.stderr), devices=list_input_devices())
    if not args.cipher:
        p.error("--cipher is required unless --selftest is given")

    parts = None
    if not args.text_mode:
        try:
            parts = build_real(args)
        except Exception as exc:  # AdapterUnavailable, or any dependency failing at import/init
            print(f"[voice] audio unavailable ({exc}); falling back to text mode", file=sys.stderr)
    real = parts is not None
    if parts is None:
        parts = (TextMic(), TextVad(), TextStt(), PrintTts(), AlwaysTrigger())
        print("[voice] text mode: type a line as 'speech'; ':q' to quit", file=sys.stderr)
    mic, vad, stt, tts, trigger = parts

    link = CipherLink([args.cipher, "--serve"], cwd=conf_cwd(args.config))
    try:
        link.start()
    except OSError as exc:
        print(f"[voice] cannot start cipher: {exc}", file=sys.stderr)
        return 2
    loop = VoiceLoop(mic, vad, stt, tts, link, trigger,
                     barge_frames=PTT_BARGE_FRAMES if args.wake else 2,
                     min_utterance_frames=MIN_UTTERANCE_FRAMES if real else 0, reminder_poll_s=REMINDER_POLL_S, say=lambda m: print(m, file=sys.stderr),
                     on_state=lambda s: print(f"[{s.value}]", file=sys.stderr) if s is not State.IDLE else None)
    try:
        loop.run()
    except KeyboardInterrupt:
        pass
    finally:
        link.close()
        report_adapter_errors(stt, tts, write=lambda m: print(m, file=sys.stderr))
    return 0


if __name__ == "__main__":
    sys.exit(main())
