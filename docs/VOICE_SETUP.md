# Voice setup (Windows, 8 GB RAM)

Goal: the cheapest working voice loop for CIPHER, fully local. Nothing here is verified yet; the model choices are candidates to test with the method in `docs/SERVE_REAL_MODEL_CHECK.md`.

## 0. Check what you already have

```powershell
python integrations\voice\doctor.py
```

The doctor only reports. It prints `PASS` or `MISSING` per item, the exact install command for each missing item, and never installs anything. It makes no network calls.

## 1. Text-to-speech: Windows SAPI (zero install)

Windows ships System.Speech. No package is needed.

```powershell
powershell -NoProfile -Command "Add-Type -AssemblyName System.Speech; (New-Object System.Speech.Synthesis.SpeechSynthesizer).GetInstalledVoices().Count"
```

A number of 1 or more means SAPI works. Voices are installed under Settings > Time & language > Speech.

## 2. Speech-to-text: faster-whisper (tiny or base)

```powershell
python -m pip install faster-whisper sounddevice
```

- Start with `tiny` (about 75 MB) for latency. Move to `base` (about 145 MB) only if transcripts are too poor.
- Models download on first use from the Hugging Face hub. This is the only network step; it is a one-time download, not part of the runtime loop.
- Choose the model with `--stt-model`, for example `python -m integrations.voice --cipher <exe> --stt-model tiny.en` (default `small.en`; `tiny.en`/`base.en` mishear more but are faster; check your mic with `--selftest`). It accepts a faster-whisper model name or a local model directory; a local directory avoids any download.
- Mic silent? `python -m integrations.voice --selftest` prints the peak level and, when it hears nothing, lists the input devices. Pick one with `--mic-device <number or name part>` (launcher: `scripts\cipher.bat -Wake -MicDevice <number>`). A 0% peak on every device usually means the mic is muted in Windows or by the mic-mute key.
- The first load prints `[voice] loading STT model <name> (first use may download it from the internet)` to stderr.
- CPU only: use `device="cpu"`, `compute_type="int8"`.
- Optional: `FasterWhisperStt(hotwords="CIPHER Synora", vad_filter=True)` biases recognition toward those names (hotwords imply `vad_filter`); both are skipped silently if the installed faster-whisper lacks the argument.
- `VoiceLoop(max_utterance_frames=940)` force-ends one utterance after about 30 s of speech so a noisy room cannot buffer forever.
- STT/TTS adapters expose `last_error()`; `doctor.run_doctor(root, adapters={"STT": stt, "TTS": tts})` prints it, answering "why is voice silent".

## 3. Push-to-talk, no VAD

The `--wake` flag is push-to-talk, not a wake word: press Enter, then speak. The adapter starts a listening turn on Enter (`EnterKeyTrigger`), and the reply is spoken with SAPI. Silero VAD still decides where each utterance ends.

### Optional local wake word (openWakeWord)

Push-to-talk stays the default. To say a wake word instead of pressing Enter:

```
python -m pip install openwakeword
python -m integrations.voice --cipher build\Release\cipher.exe --wake-word hey_jarvis
```

- `--wake-threshold 0.5` (default) is the score needed to fire; raise it if it triggers on room noise, lower it if it misses you.
- The pretrained models download on first use (needs network once; the running loop is then fully local).
- The pretrained openWakeWord models are licensed CC BY-NC-SA 4.0 (non-commercial use only).
- There is no pretrained "hey cipher". Train a custom model with openWakeWord and pass its path: `--wake-word C:\models\hey_cipher.onnx`.
- If `openwakeword` is not installed the program exits with "pip install openwakeword"; `python -m integrations.voice.doctor` is unchanged unless the doctor is asked about a wake word (`run_doctor(root, wake_word=...)`).
- Status: unit-tested with a fake scorer only. Not verified on live audio or with a real model.

Keep the microphone check simple: `sounddevice.query_devices()` must list an input device (`max_input_channels > 0`).

## 4. Local model to download

Try one GGUF at a time and measure before trying another. Thinking mode must be off for latency.

| Model (GGUF) | Why try it | Get it |
|--------------|------------|--------|
| Qwen2.5-3B-Instruct Q4_K_M | Baseline, recommended (about 2.1 GB) | Hugging Face `Qwen/Qwen2.5-3B-Instruct-GGUF` |
| qwen3.5 4B Q4 | Candidate upgrade, unverified | Official GGUF repo; check the file size |
| gemma4 E2B | Small candidate, unverified | Official GGUF repo |
| smaller Qwen (for example Qwen2.5-1.5B-Instruct Q4) | Lower latency fallback, unverified | Official GGUF repo |

Put the file in `<cipher home>\models\` (the launcher picks the first `*.gguf` there) or set `llama_model_path` to it. Thinking mode off for latency; the CIPHER flag name for this is unverified (see section 7).

## 5. RAM budget (8 GB total)

Rough working-set estimates. Measure with Task Manager during a real request; these are not measured here.

| Component | Approx. RAM | Notes |
|-----------|-------------|-------|
| Windows 11 and desktop | 3.0 to 3.5 GB | Baseline before anything runs |
| llama.cpp + Qwen2.5-3B Q4_K_M | 2.5 to 3.0 GB | Model file is about 2.1 GB |
| llama.cpp + qwen3.5 4B (Q4) | 3.0 to 3.8 GB | Estimate; check file size after pull |
| llama.cpp + gemma4 E2B | 2.0 to 2.8 GB | Estimate |
| CIPHER (`cipher --serve`) | under 50 MB | Estimate |
| faster-whisper tiny (int8) | 0.2 to 0.4 GB | Estimate |
| faster-whisper base (int8) | 0.4 to 0.6 GB | Estimate |
| sounddevice, PowerShell SAPI | under 0.1 GB | Estimate |

Rule of thumb: keep a 1.5 GB headroom. Only one LLM at a time. If the model and STT run together, prefer a smaller GGUF with whisper tiny.

## 6. Latency measurement checklist

Use the `SERVE_REAL_MODEL_CHECK.md` method for the LLM part, then add voice stages.

- [ ] Warm the model first (one request, discard the result). Record cold start separately.
- [ ] Per run, record: record-to-release, STT time, LLM time (write to response), TTS start time, first audible word.
- [ ] Run at least 6 warm requests per model. Report median and max, not only the mean.
- [ ] Record reply bytes and sentence count (regex `.`, `!`, `?` followed by space or end), as in the serve check.
- [ ] Record peak RAM from Task Manager during the run.
- [ ] Mark anything not measured as unmeasured. Do not copy numbers from this document.
- [ ] Commit the table with the model name, llama.cpp build or release, and date.

## 7. Known gaps

- No measured numbers exist yet for STT, TTS, or time to first token.
- Thinking-mode flag name is unverified.
- Push-to-talk (`--wake`, press Enter then speak) is wired into the voice adapter; barge-in and stop phrase are not yet verified on hardware.
