"""`--selftest`: record a few seconds from the mic, print the peak level and what STT heard."""

import array
import sys

SELFTEST_SECONDS = 3
SELFTEST_FRAME_S = 0.032  # matches real_adapters.FRAME / RATE
MIN_PEAK_PERCENT = 2      # below this the mic is effectively silent (muted or wrong device)


def peak_percent(frames) -> int:
    peak = 0
    for f in frames:
        samples = array.array("h")
        samples.frombytes(f[: len(f) // 2 * 2])
        if sys.byteorder == "big":
            samples.byteswap()
        peak = max([peak, *(abs(s) for s in samples)])
    return round(peak * 100 / 32768)


def run_selftest(mic, stt, frames: int = round(SELFTEST_SECONDS / SELFTEST_FRAME_S), write=print, devices=()) -> int:
    """Returns 0 if the mic had signal and STT ran, else 1."""
    write(f"[selftest] recording ~{frames * SELFTEST_FRAME_S:.0f}s: speak now")
    got = [f for f in (mic.read_frame(1.0) for _ in range(frames)) if f]
    peak = peak_percent(got)
    write(f"[selftest] peak {peak}% of full scale over {len(got)} frames")
    rc = 0
    if peak < MIN_PEAK_PERCENT:
        write("[selftest] no signal: check the mic is unmuted (mic-mute key, Settings > Sound > Input volume)")
        for index, name in devices:
            write(f"[selftest]   input device {index}: {name}")
        if devices:
            write("[selftest] try another one with --mic-device <number> (jarvis.bat -MicDevice <number>)")
        rc = 1
    try:
        write(f"[selftest] heard: {stt.transcribe(got).strip()!r}")
    except Exception as exc:
        write(f"[selftest] stt failed: {type(exc).__name__}: {str(exc)[:120]}")
        rc = 1
    return rc
