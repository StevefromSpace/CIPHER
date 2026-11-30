# Port notes: OpenJarvis (read-only study)

Reference: `_reference/OpenJarvis` (Apache-2.0), read from `src/openjarvis/speech/`, `memory/`, `sessions/`, `cli/_voice_chat.py`.
Compared with `integrations/voice/{core,link,real_adapters}.py`, `src/memory.cpp`, `src/serve_mode.cpp`.
Nothing was copied. Paths below are relative to `src/openjarvis/` unless noted.

## 1. Where OpenJarvis is better (and where it is not)

**Interruption handling: CIPHER is ahead.** OpenJarvis has no barge-in. `cli/_voice_chat.py` handles only
`KeyboardInterrupt` (~lines 205, 232) and a time-bounded thread join (~324). `speech/voice_io.py` is a blocking
record-then-play pair (`record_until_silence`, `play_wav` ending in `sd.wait()`). CIPHER's `VoiceLoop` has the
state machine, `EchoGuard` grace window, raised VAD threshold while speaking, link-level `cancel`, and keeps the
interrupting frames as the start of the next utterance. Nothing to port.

**STT**
- `speech/faster_whisper.py:100-168`: `transcribe(audio, format, language, hotwords)`. Passes `hotwords` together
  with `vad_filter=True` (a hotword alone makes Whisper hallucinate the word in noise), only if the installed
  `faster-whisper` signature accepts it. Returns text plus per-segment timing. `_resolve_compute_type` (line 46)
  picks the compute type from the device. Temp file uses `delete=False` + manual unlink (Windows exclusive-handle bug).
- `speech/_discovery.py`: probes backends in priority order, first with a true `health()` wins; `last_error()` says why one failed.
- CIPHER's `FasterWhisperStt.transcribe(frames)` has no hotwords, VAD filter, compute-type choice or `last_error`.

**TTS**
- `speech/tts.py`: one ABC (`synthesize`, `available_voices`, `health`) and a `TTSResult` with duration and sample rate.
- `speech/kokoro_tts.py`: per-language pipeline cache guarded by an `RLock` so an eviction never closes a pipeline
  another thread is using (lines 132-134); `close()`; imports serialised under a lock.
- Neither OpenJarvis path streams sentence by sentence. CIPHER's `split_sentences` + `Tts.busy()` is the better design.

**VAD**
- `speech/voice_io.py`: fixed RMS threshold 500, 1.5 s end-silence, 5 s startup give-up, 30 s hard ceiling.
  Weaker than CIPHER's Silero / adaptive `EnergyVad`. Only the hard max-length ceiling is new to us: CIPHER has
  `listen_timeout_frames` (no speech started) but no cap on one long utterance.

**Memory**
- `memory/store.py`: `Fact(text, source, created_at, trust)`; `add` dedupes case-insensitively, evicts oldest past
  `max_facts`, cross-process file lock (Windows variant at line 37). A later untrusted copy demotes an earlier
  trusted duplicate; only explicit review promotes (`promote_reviewed`). `trusted_for_recall` fails closed on unknown tiers.
- `memory/extractor.py`: LLM extraction of durable facts as a JSON array, capped (10 per turn, 200 chars),
  `extract` never raises, `_coerce_to_list` tolerates sloppy model output.
- `memory/service.py`: background queue/thread (`submit`, `_loop`, `_process`) so extraction never blocks the reply;
  injection scan before storing.
- Search: OpenJarvis facts have no search (list and inject). CIPHER's `search_memory_snippets`
  (`src/memory.cpp:600`) does substring match over id/category/content with a one-line sanitiser. Equal or ahead.

**Sessions**
- `sessions/session.py`: SQLite `SessionStore`; `get_or_create`, `save_message`, `consolidate` (summarise oldest
  half, keep recent half, summary stored as a system message, line 237), `decay(max_age_hours)` (line 268),
  `link_channel` (one session across channels).
- `sessions/compression.py:39`: `RuleBasedPrecompression`, no LLM, truncates tool output over 2000 chars.
- CIPHER serve mode (`src/serve_mode.cpp`) keys state by `session` per request and persists fields via
  `MemoryCommands`; it has no consolidation or expiry.

## 2. Ranked ideas to re-implement from design

| # | Idea | Size | Target | New dep? |
|---|------|------|--------|----------|
| 1 | Max-utterance ceiling in LISTENING (force `_finish_utterance` after N frames) so a noisy room cannot buffer forever | S (~10 lines + test) | `integrations/voice/core.py` | No |
| 2 | STT hotwords (e.g. "CIPHER", "Synora") plus `vad_filter=True`, guarded by a signature check for older releases | S | `integrations/voice/real_adapters.py` `FasterWhisperStt` | No (already optional) |
| 3 | STT/TTS `last_error()` surfaced in `doctor.py`, so "why is voice silent" is answerable | S | `integrations/voice/doctor.py`, `real_adapters.py` | No |
| 4 | Memory dedupe: case-insensitive duplicate check on `set` content, plus entry cap with oldest-first eviction | S | `src/memory.cpp` `MemoryStore::set` | No |
| 5 | Session expiry: drop session state idle past a configured age (`decay`) | M | `src/serve_mode.cpp`, `src/memory.cpp` | No |
| 6 | Rule-based tool-output truncation (no LLM) before history grows | S | `cipher_assistant` history path | No |
| 7 | Session consolidation: replace oldest half with a short extractive summary line | M | assistant history, only if long sessions become real | No |
| 8 | Fact extraction after an exchange, off the reply path, with caps and never-throws parsing | L | optional tool; adds an LLM call per turn, so owner decision first | No, but a product decision |
| 9 | Windows temp-file pattern (`delete=False` + manual unlink) for any adapter that hands PyAV/ffmpeg a path | S | `integrations/voice/real_adapters.py` | No |

Items 1-4 are small and each fits one PR with a regression test. 5-8 need owner confirmation of scope first.

## 3. Skip

- Cloud STT/TTS backends (`deepgram.py`, `openai_whisper.py`, `openai_tts.py`, `elevenlabs_tts.py`, `cartesia_tts.py`):
  violate local-first and provider independence (AGENTS directive 1); same stance as S6 cloud fallback (design-only).
- `kokoro_tts.py` import-lock machinery and pipeline cache: Python-ML specific and heavy; CIPHER uses SAPI/Piper.
- Backend discovery/registry (`_discovery.py`, `CompressionRegistry`): abstraction for many backends; CIPHER has two adapters per role.
- `ModelSummarization` / `TieredSummaries` compressors: need a model call per compression; speculative.
- Cross-process file lock in `FactStore`: CIPHER atomic recoverable write (`memory.cpp:519`) covers its single-writer case.
- Blocking `play_wav` / `sd.wait()`: incompatible with barge-in.
- Channel linking (`link_channel`): no multi-channel identity requirement in CIPHER.

## 4. Licence note

OpenJarvis is Apache-2.0. Ideas and behaviours are not copyrightable; this document describes design only.
CIPHER implementations must be written fresh from these notes, with no copied code, comments, identifiers or
prompt text (the extractor system prompt in particular). Since nothing is copied, Apache NOTICE obligations do
not attach. Credit line for commit messages or docs where an idea is adopted:
"Design inspired by OpenJarvis (Apache-2.0); independently implemented." Any new dependency still needs an ADR;
none of items 1-7 or 9 need one.
