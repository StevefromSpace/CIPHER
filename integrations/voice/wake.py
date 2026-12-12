"""CIPHER's own wake-word detector: template keyword spotting (MFCC + DTW), numpy only.

The owner enrolls a few recordings of any phrase. Detection slides over the last ~1.5 s of mic audio,
matches each template with dynamic time warping and fires when the best normalized distance is under the
threshold stored at enrollment. numpy is imported lazily so the rest of the voice package works without it.
shortcut: speaker-dependent template matching, less noise-robust than trained neural models; tune the threshold.
"""

import math

RATE = 16000
FRAME_LEN = 400          # 25 ms
HOP = 160                # 10 ms
N_FFT = 512
N_MELS = 26
N_MFCC = 13
WINDOW_S = 1.5
STEP_SAMPLES = 4000      # run a detection step every 250 ms of new audio
GATE_S = 0.5             # energy gate looks at the last 0.5 s
MIN_RMS = 300.0          # int16 RMS below this counts as silence: no DTW is run
REFRACTORY_S = 2.0
TAKES = 3
TAKE_S = 2.0
THRESHOLD_MARGIN = 1.2
ACTIVE_DB = 20.0         # frames within 20 dB of the loudest frame are "speech" (trim + mean normalization)
MIN_PHRASE_FRAMES = 20   # 200 ms


class WakeError(Exception):
    """Wake-word setup problem with a message fit for the user."""


def _np():
    try:
        import numpy as np
    except ImportError as exc:
        raise WakeError("the wake word needs numpy (python -m pip install numpy)") from exc
    return np


def _tables(np):
    """Hamming window, mel filterbank (N_MELS x N_FFT/2+1) and DCT matrix (N_MFCC x N_MELS)."""
    mel = lambda f: 2595.0 * np.log10(1.0 + f / 700.0)
    inv = lambda m: 700.0 * (10.0 ** (m / 2595.0) - 1.0)
    pts = inv(np.linspace(mel(0.0), mel(RATE / 2), N_MELS + 2))
    bins = np.floor((N_FFT + 1) * pts / RATE).astype(int)
    fb = np.zeros((N_MELS, N_FFT // 2 + 1))
    for m in range(1, N_MELS + 1):
        lo, mid, hi = bins[m - 1], bins[m], bins[m + 1]
        for k in range(lo, mid):
            fb[m - 1, k] = (k - lo) / max(mid - lo, 1)
        for k in range(mid, hi):
            fb[m - 1, k] = (hi - k) / max(hi - mid, 1)
    n = np.arange(N_MELS)
    dct = np.cos(math.pi / N_MELS * (n + 0.5) * np.arange(N_MFCC)[:, None]) * math.sqrt(2.0 / N_MELS)
    return np.hamming(FRAME_LEN), fb, dct


_TABLES = None


def _raw_features(pcm):
    """pcm: 1-D int16/float samples -> (mfcc (T, 13), log frame energy (T,)). T may be 0."""
    global _TABLES
    np = _np()
    if _TABLES is None:
        _TABLES = _tables(np)
    win, fb, dct = _TABLES
    x = np.asarray(pcm, dtype=np.float64)
    if x.size < FRAME_LEN:
        return np.zeros((0, N_MFCC)), np.zeros(0)
    frames = np.lib.stride_tricks.sliding_window_view(x, FRAME_LEN)[::HOP]
    energy = np.log(np.sum(frames ** 2, axis=1) + 1e-10)
    pre = np.concatenate([frames[:, :1], frames[:, 1:] - 0.97 * frames[:, :-1]], axis=1)  # pre-emphasis
    power = np.abs(np.fft.rfft(pre * win, n=N_FFT, axis=1)) ** 2
    logmel = np.log(power @ fb.T + 1e-10)
    return logmel @ dct.T, energy


def _active(energy):
    return energy >= energy.max() - ACTIVE_DB * math.log(10) / 10.0


def mfcc(pcm):
    """13 MFCCs per 10 ms hop (25 ms Hamming frames), per-utterance mean normalized: shape (T, 13)."""
    feats, _ = _raw_features(pcm)
    return feats - feats.mean(axis=0) if len(feats) else feats


def phrase_features(pcm):
    """MFCCs of the speech part of a recording (silence trimmed by energy); None if too short/silent."""
    feats, energy = _raw_features(pcm)
    if len(feats) == 0:
        return None
    idx = _np().flatnonzero(_active(energy))
    feats = feats[idx[0]:idx[-1] + 1]
    if len(feats) < MIN_PHRASE_FRAMES:
        return None
    return feats - feats.mean(axis=0)


def dtw_distance(template, window):
    """Subsequence DTW: best match of the whole template anywhere in window, normalized by path length.
    Both are (T, 13) feature arrays. 0 for identical input; larger = less alike."""
    np = _np()
    n, m = len(template), len(window)
    if n == 0 or m == 0:
        return float("inf")
    sq = (template ** 2).sum(1)[:, None] + (window ** 2).sum(1)[None, :] - 2.0 * template @ window.T
    cost = np.sqrt(np.maximum(sq, 0.0))
    inf = float("inf")
    d = np.full((n + 1, m + 1), inf)
    ln = np.zeros((n + 1, m + 1))
    d[0, :] = 0.0  # free start anywhere in the window
    for k in range(2, n + m + 1):  # anti-diagonals: cells on one are independent
        i = np.arange(max(1, k - m), min(n, k - 1) + 1)
        j = k - i
        opts = np.stack([d[i - 1, j - 1], d[i - 1, j], d[i, j - 1]])
        lens = np.stack([ln[i - 1, j - 1], ln[i - 1, j], ln[i, j - 1]])
        pick = opts.argmin(axis=0)
        sel = np.arange(len(i))
        d[i, j] = cost[i - 1, j - 1] + opts[pick, sel]
        ln[i, j] = lens[pick, sel] + 1.0
    last = d[n, 1:] / np.maximum(ln[n, 1:], 1.0)
    return float(last.min())


def pairwise_threshold(templates, margin=THRESHOLD_MARGIN):
    """Largest template-to-template distance times margin."""
    worst = max(dtw_distance(a, b) for i, a in enumerate(templates) for j, b in enumerate(templates) if i != j)
    return worst * margin


def save_templates(path, templates, threshold):
    """np.savez of concatenated features + lengths + threshold (no pickle). Writes exactly `path`."""
    np = _np()
    with open(path, "wb") as fh:
        np.savez(fh, feats=np.concatenate(templates), lengths=np.array([len(t) for t in templates]),
                 threshold=np.array(float(threshold)))


def load_templates(path):
    """-> (list of (T, 13) arrays, threshold). Raises WakeError for a missing/invalid file."""
    np = _np()
    try:
        with np.load(path, allow_pickle=False) as z:
            feats, lengths, threshold = z["feats"], z["lengths"], float(z["threshold"])
    except OSError as exc:
        raise WakeError(f"wake template file not readable: {path} ({exc})") from exc
    except (ValueError, KeyError, EOFError) as exc:
        raise WakeError(f"{path} is not a CIPHER wake template file ({exc}); enroll with --enroll-wake") from exc
    if (feats.ndim != 2 or feats.shape[1] != N_MFCC or lengths.ndim != 1 or len(lengths) == 0
            or lengths.min() < 1 or lengths.sum() != len(feats) or not math.isfinite(threshold)):
        raise WakeError(f"{path} is not a valid wake template file; enroll with --enroll-wake")
    return list(np.split(feats, np.cumsum(lengths)[:-1])), threshold


class WakeDetector:
    """Feed int16 samples; process() returns True when the phrase is heard. Not thread-safe."""

    def __init__(self, templates, threshold, min_rms=MIN_RMS, refractory_s=REFRACTORY_S):
        self._np = _np()
        self.templates, self.threshold, self._min_rms = templates, threshold, min_rms
        longest = max(len(t) for t in templates) * HOP / RATE
        self._win = int(max(WINDOW_S, longest + 0.3) * RATE)
        self._buf = self._np.zeros(0, dtype=self._np.int16)
        self._since_step = 0
        self._cooldown = 0  # samples of audio still to ignore after a fire
        self._refractory = int(refractory_s * RATE)
        self.last_distance = float("inf")

    def process(self, samples):
        np = self._np
        self._buf = np.concatenate([self._buf, samples])[-self._win:]
        self._since_step += len(samples)
        self._cooldown = max(0, self._cooldown - len(samples))
        if self._since_step < STEP_SAMPLES:
            return False
        self._since_step = 0
        if self._cooldown or not self._loud_enough():
            return False
        self.last_distance = self._best_distance()
        if self.last_distance <= self.threshold:
            self._cooldown = self._refractory
            self._buf = self._buf[:0]
            return True
        return False

    def _loud_enough(self):
        tail = self._buf[-int(GATE_S * RATE):].astype(self._np.float64)
        return len(tail) > 0 and math.sqrt(float((tail ** 2).mean())) >= self._min_rms

    def _best_distance(self):
        feats, energy = _raw_features(self._buf)
        if len(feats) == 0:
            return float("inf")
        feats = feats - feats[_active(energy)].mean(axis=0)  # mean over speech frames only
        return min(dtw_distance(t, feats) for t in self.templates)


class WakeWordTrigger:
    """Fires when the enrolled phrase is heard. Fed mic frames (int16 bytes) via feed(); fired() reports and clears."""

    def __init__(self, detector):
        self._det = detector
        self._fired = False

    def feed(self, frame: bytes) -> None:
        np = self._det._np
        if self._det.process(np.frombuffer(frame, dtype=np.int16)):
            self._fired = True

    def fired(self) -> bool:
        was, self._fired = self._fired, False
        return was


def enroll(mic, path, say=print, takes=TAKES, take_s=TAKE_S, min_rms=MIN_RMS):
    """Record `takes` phrases from mic (read_frame(timeout) -> int16 bytes), save templates + threshold to path."""
    np = _np()
    templates = []
    for n in range(1, takes + 1):
        say(f"Say your wake phrase now (take {n} of {takes})")
        chunks, got = [], 0
        for _ in range(int(take_s * RATE / 512) * 4):  # bounded: mic timeouts return b""
            frame = mic.read_frame(0.1)
            if frame:
                chunks.append(np.frombuffer(frame, dtype=np.int16))
                got += len(chunks[-1])
            if got >= take_s * RATE:
                break
        pcm = np.concatenate(chunks) if chunks else np.zeros(0, dtype=np.int16)
        if len(pcm) == 0 or np.sqrt((pcm.astype(np.float64) ** 2).max()) < min_rms:
            raise WakeError(f"take {n} was silent: no sound heard from the microphone. Check it is not muted "
                            "(python -m integrations.voice --selftest shows the level), then enroll again")
        feats = phrase_features(pcm)
        if feats is None:
            raise WakeError(f"take {n} was too short to be a phrase (under {MIN_PHRASE_FRAMES * HOP / RATE:.1f} s "
                            "of speech); say the whole phrase after the prompt, then enroll again")
        templates.append(feats)
    threshold = pairwise_threshold(templates)
    save_templates(path, templates, threshold)
    say(f"Saved {takes} takes to {path} (threshold {threshold:.2f}). Use: --wake-word {path}")
    return threshold
