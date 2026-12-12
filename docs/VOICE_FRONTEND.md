# Voice front-end prototype (V3)

> **Prototype, outside the C++ core.** Not part of the CIPHER build, no CMake
> change, no new core dependency. Concept and slices: `docs/VOICE_CONCEPT.md`
> (PR #98). Protocol: `docs/CIPHER_API.md`.

`integrations/voice/` drives `cipher --serve` over JSON Lines on the child
process stdin/stdout, like `integrations/synora/client.py`. The core is Python 3
standard library only. Everything audio-related is an OPTIONAL adapter, imported
lazily.

## Run

```
python -m integrations.voice --cipher <path to cipher exe> --config <path to cipher.conf> --text-mode
```

- `--text-mode`: typed lines act as speech, replies are printed. No audio libraries, works in CI. `:q` quits.
- Without `--text-mode`: real audio adapters are tried; if the microphone, VAD or STT cannot be built the program prints why and falls back to text mode. If no TTS works, replies are printed.
- `--wake`: push-to-talk. Press Enter, then speak to start one listening turn. It is not a wake word; no wake word is built. Without it, listening is continuous (use headphones).
- `--piper-model <voice.onnx>`: use Piper for TTS; otherwise Windows SAPI is used.
- `--config`: the file must be named exactly `cipher.conf`. `cipher` reads `cipher.conf` from its working directory, so the process is started in that file's folder.

## States

`IDLE -> LISTENING -> THINKING -> SPEAKING -> IDLE`.

- LISTENING ends after silence frames following speech; the STT text is sent as `{"id","session","text"}`.
- Replies are split into sentences (`split_sentences`) and spoken one at a time, so the first sentence is spoken without waiting for the rest of the text. CIPHER still returns whole replies (no streaming, V1).
- **Barge-in:** speech detected (2 consecutive frames) in THINKING or SPEAKING stops TTS, clears the queued sentences, sends `{"id","session","cancel":true}` for the in-flight request, and returns to LISTENING, keeping the interrupting speech as the start of the next utterance. Replies for a cancelled id are dropped. A `cancelled` status, an old core that answers `bad_request` or ignores the cancel line, non-JSON lines, and unknown extra fields are all tolerated. Any other or unknown status with a `text` is spoken as-is. A dead or missing cipher process is reported and a spoken fallback is used.
- **Echo guard:** no barge-in for 0.6 s after each sentence starts, and a raised VAD threshold (0.85 vs 0.5 for Silero) while speaking. This is a mitigation only. Use headphones; software echo cancellation is not built.

## Optional dependencies (NOT installed by CIPHER, untested here)

| Piece | Package / tool |
|-------|----------------|
| Mic / speaker | `sounddevice` (+ `numpy`) |
| VAD | `silero-vad` (+ `torch`, `numpy`) |
| STT | `faster-whisper` (models are downloaded by that package on first use: that is a network fetch you trigger, not CIPHER) |
| TTS | Piper CLI (`piper` on PATH + a voice file), or Windows SAPI via PowerShell `System.Speech` (nothing to install) |

kokoro-onnx and webrtcvad adapters are not written. The real adapters in
`integrations/voice/real_adapters.py` have not been run against hardware in CI;
treat them as a starting point.

## Safety

No secrets, no API keys, no network sockets are opened by this code. It spawns
only the `cipher` executable you name and, for SAPI/Piper, `powershell`/`piper`;
reply text is passed over stdin, never in a command line. Spoken input is
untrusted: it is sent as ordinary text, so it gets the same permission policy
as typed input. A tool confirmation (`yes`) is not handled by voice.

## Stop phrases

A finished utterance that is exactly "stop", "cancel", "stop talking" or "be quiet"
(case and punctuation ignored) stops TTS, cancels any pending request and returns
to idle without being sent to the model. Substrings never match ("stop the music
at 5" goes to the model as usual). Design inspired by OVOS-STOP-1 (Apache-2.0
spec); independently implemented.

## Tests

`python -m unittest discover -s integrations` (the CI Python job) runs
`integrations/voice/tests/`: chunker, echo guard, state machine, barge-in
cancel, and the link against a fake `cipher --serve` subprocess
(`tests/fake_serve.py`).

## Verified on real hardware (2026-11-30)

Verified on real mic+speaker 2026-11-30: replies ~10 s end to end with qwen2.5:3b on 8 GB RAM; barge-in/stop phrase not yet reported.

## Verified end to end (text mode, 2026-11-30)

Real `cipher --serve` (profile `assistant`, `serve_warmup=true`, Ollama `qwen2.5:3b` at the time, main at 2b74f21; Ollama has since been removed, use `llama_model_path`) driven by `python -m integrations.voice --text-mode`: two turns ("Hi, who are you?", "What is a mutex in one sentence?") went IDLE -> LISTENING -> THINKING -> SPEAKING and returned plain one-sentence replies. Not verified: real microphone/VAD/STT/TTS, barge-in against a real model, echo. Known quirk: if stdin hits EOF while a reply is pending (piped input), the reply is lost; feed input interactively.
