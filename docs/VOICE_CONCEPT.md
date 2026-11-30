# Voice assistant concept

> **Concept, not built, no owner approval implied.** Nothing here is
> implemented, scheduled, or decided. Every model name and number below is a
> candidate or an estimate to test, not a result. Canonical state stays in
> `docs/PROJECT_STATE.md`, `docs/DECISIONS.md`, `docs/ROADMAP.md`.

## 1. Goal

A calm, concise, local voice assistant for CIPHER ("Jarvis-like" in manner
only): speak, get a short spoken answer, interrupt at any time. Local-first and
provider-independent (AGENTS.md directives); no cloud speech or model service.

Persona: calm, concise, helpful. No use of the film character's name, branding,
or voice, and no voice cloning of any real person or character.

## 2. Architecture

CIPHER core stays text-only. Voice is a separate front-end process that talks to
`cipher --serve` (JSON Lines on stdin/stdout, `docs/CIPHER_API.md`), per VISION
"interfaces that can evolve independently of the core". The same shape Synora
already uses (`docs/SYNORA_TUTOR_INTEGRATION.md`).

```
mic -> VAD (Silero) -> STT -> [voice front-end] -> cipher --serve -> reply text
speaker <- audio queue <- sentence-chunked TTS <-------------------+
```

- STT candidates: faster-whisper, or Qwen3-ASR 0.6B.
- TTS candidates: Kokoro-82M, or Piper.
- The front-end owns audio, VAD, wake word, and the playback queue. The core
  owns the model, memory, tools, and permissions. The core never touches audio.
- No new core dependency. All speech components live outside the core binary.

## 3. Interruption (barge-in)

Run VAD continuously, including while speaking. On detected user speech:

1. stop playback and clear the audio queue;
2. cancel the in-flight CIPHER request (needs V0 below; until then ignore its
   reply by `id`, which is today's behavior);
3. start a new utterance.

Echo handling (the speaker re-entering the mic is the main failure):

- prefer headphones;
- grace period after TTS starts before barge-in is armed;
- raised VAD threshold while speaking;
- novel-word trigger: only treat speech as an interrupt if the partial STT text
  has words not present in the text being spoken.

Software echo cancellation is out of scope for the first prototype.

## 4. The CIPHER gap

Known limits today (`docs/HANDOFF.md` section 6, `docs/CIPHER_API.md`):

- no cancel or replace-in-flight request: the running generation finishes;
- no streaming: whole answers only (llama.cpp CPU-only, Ollama whole replies).

Proposed small slices, each its own issue, test first, owner approval before
any starts:

| Slice | Content |
|-------|---------|
| V0 | Cancel request for an in-flight `id` (core, scripted-backend tests). |
| V1 | Streamed or sentence-chunked replies over serve, so TTS can start early. |
| V2 | Wake word or push-to-talk in the front-end. Push-to-talk first. |
| V3 | Voice front-end prototype, outside the core, mock-first, no live model in CI. |
| V4 | Tool use by voice. Owner confirmation by exact `yes` (as in PR #62); no tool tier (`Safe`/`Monitor`/`Ask`/`Block`) bypassed; a misheard STT result must never count as consent. |

V4 is last on purpose: spoken input is untrusted and error-prone, so it gets the
same permission policy as typed input, never a looser one.

## 5. Latency budget

Hardware: 8 GB RAM, CPU. Measured (`docs/SERVE_REAL_MODEL_CHECK.md`, one run,
`qwen2.5:3b`): first turn 27.4 s (cold load), warm replies roughly 5-8 s for a
whole answer (about 4 s in some turns). Time-to-first-audio has not been
measured.

Target (unmeasured, a goal not a result): under about 2 s from end of speech to
first audio. Whole-answer generation cannot meet this, which is why V1
(sentence chunks) matters. Rough budget to verify: VAD end-point ~0.3 s, STT
~0.3-0.5 s, first model sentence ~1 s, TTS first chunk ~0.2 s. Every figure is
a guess until measured; RAM must also hold STT, TTS, and the LLM at once.

## 6. Candidate local models (unverified)

Qwen3.5 4B, Gemma 4 E2B, Granite 4.2 3B. Reported as Apache-2.0 in roundup
sources that have not been verified against the vendors' own pages. Test each
for latency, RAM, and tutor-style quality before choosing. Thinking mode off:
reasoning tokens cost latency a voice loop cannot spend. `qwen2.5:3b` is the
only model measured so far.

## 7. Licensing note

All candidate components (Silero VAD, faster-whisper, Qwen3-ASR, Kokoro, Piper,
the models above) are believed to be Apache-2.0 or MIT. Verify each license,
including model weights and voice data, before adopting; Piper voices vary per
voice. Record provenance in `THIRD_PARTY_NOTICES.md` if adopted. The repo has
no `LICENSE` file (DECISIONS 23).

## 8. Risks

- Echo and false barge-ins make it feel broken; headphones may be required.
- Latency target may not be reachable on 8 GB CPU with a 3-4B model.
- Memory pressure from three resident models.
- Misheard commands reaching tools (mitigated by V4 rules above).
- Always-on mic privacy: needs an explicit on/off, a visible indicator, no
  recording to disk by default, and no audio leaving the machine.
- Spoken-reply style: markdown, code, and long lists read badly aloud; the
  tutor reply sanitizer is a starting point only.

## 9. Open owner decisions

1. Whether to pursue voice at all, and when (nothing here implies yes).
2. LICENSE (DECISIONS 23 deferred).
3. Pulling any new model (STT, TTS, or LLM): disk, RAM, network download.
4. New dependencies for the voice front-end (Python audio and speech
   packages); HANDOFF section 4 says no new dependencies without the owner.
5. Core slices V0/V1 (touch `--serve` and the JSON contract).
6. Mic access and always-on policy.
