# Synora Tutor Integration

Status: proposal. Deadline: 2026-12-29. Canonical serve contract:
`docs/CIPHER_API.md`; Synora is one client and profile of it, not the contract.

## 1. Goal and non-goals

Goal: use CIPHER as the text "brain" of a voice tutor inside the external app
Synora. Synora does speech-to-text (STT) and text-to-speech (TTS); CIPHER turns
a transcribed utterance into a short, speakable tutor reply.

CIPHER is an ALTERNATIVE backend inside Synora, not the primary one: Synora
keeps its own default path, and CIPHER is used where local, provider-independent
operation is wanted.

Non-goals: audio in CIPHER, HTTP server, tool use in tutor mode, new
dependencies, mandatory cloud use (an OPTIONAL, off-by-default cloud fallback
is slice S6, see `docs/CLOUD_FALLBACK.md`), any use of `EventMessage` (reserved for the voice path in
`docs/ROADMAP.md`, line ~202; this plan stays text-only on purpose).

We have no Synora source. Assumption: Synora can spawn a child process and
read/write its stdin/stdout. Everything below is verified against that only.

## 2. Verified starting point

| Fact | Where |
|------|-------|
| `main()` is a REPL, no CLI flags, config file `cipher.conf` | `src/main.cpp` |
| `ContextBudget` has `max_prompt_bytes` 32768, `max_context_bytes` 131072, `max_history_turns` 20; only `max_prompt_bytes` is enforced | `include/cipher/assistant_backend.hpp`, `src/assistant_backend.cpp` (Invariant 5 comment) |
| No `ConversationHistory` class exists | repo-wide search |
| Ollama backend is stateless `/api/generate` with one prompt string | `src/ollama_backend.cpp` (`build_generate_body`) |
| nlohmann/json 3.11.3 is already vendored | `CMakeLists.txt:184` |
| Default model `qwen2.5:3b`; config has `ollama_port` but no model key | `src/config.cpp` |
| Memory with permission policy; `ask --memory` needs exact `yes` | `include/cipher/memory.hpp`, `src/ask_commands.cpp` |
| `ScriptedBackend` test double exists | `tests/test_ask_commands.cpp` |
| Mock-only external adapter pattern | `integrations/ovos/`, `integrations/contract.py` |

Hardware: 8 GB RAM, Ollama local only. `qwen2.5:3b` failed the tool loop
(Phase C), so tutor mode uses plain chat with no tools.

## 3. Design

### 3.1 Serve mode (`cipher --serve`)

JSON Lines on stdin/stdout, one object per line, UTF-8, loopback-free
(no sockets at all). Ollama stays on loopback as today.

Request: `{"id":"7","session":"s1","text":"what is a fraction?"}`
Response: `{"id":"7","text":"A fraction is ...","status":"ok"}`

| status | Meaning | `text` |
|--------|---------|--------|
| `ok` | reply produced | tutor reply |
| `bad_request` | malformed JSON, missing field | short speakable apology |
| `too_long` | input over `max_prompt_bytes` | ask the learner to shorten |
| `busy` | one request already in flight | "one moment" |
| `timeout` | backend exceeded `tutor_timeout_seconds` | speakable retry prompt |
| `backend_unavailable` | Ollama down or model missing | speakable fallback |

An optional `"source":"cloud"` field appears only when the S6 cloud fallback
produced the reply (`docs/CLOUD_FALLBACK.md`).

Rules: strictly one response per request, echoing `id`; stdout carries only
protocol lines, logs go to stderr/the existing logger; EOF on stdin exits 0;
the REPL path is untouched when `--serve` is absent. Requests are handled
sequentially through `AssistantManager::submit`.

### 3.2 Tutor persona and state

- A fixed system prompt (in code, not user-editable): plain spoken English,
  at most 3 short sentences, no markdown, lists, or code fences, one question
  back to check understanding, level-appropriate wording.
- A reply sanitizer strips markdown characters and truncates at
  `tutor_max_reply_bytes` on a sentence boundary, so TTS never reads symbols.
- State per session: `topic`, `level` (beginner/intermediate/advanced) stored
  through existing memory under keys `tutor_<session>_topic` and
  `tutor_<session>_level`, category `preference`, written only when the
  learner or Synora sets them via a request field or an explicit "set topic"
  utterance, and only when the memory `PermissionPolicy` allows. `memory_deny`
  disables persistence entirely; the tutor then works from in-process state.
- Free-text learner utterances are never persisted (privacy, section 6).

### 3.3 Bounded context (closes the deferred ContextBudget item)

- New `ConversationHistory`: ring of (user, assistant) turns per session id,
  in process only, built into the prompt as plain role-tagged text because
  `/api/generate` is stateless.
- Enforce `max_history_turns` and `max_context_bytes` in
  `validate_assistant_request`, dropping oldest turns first, never the system
  prompt or the current utterance. Tutor default is 6 turns (not 20) for
  3B-model latency and RAM.
- Cap live sessions (e.g. 4, least recently used evicted).
- Update the Invariant 5 comment and `docs/PROJECT_STATE.md` when merged.

### 3.4 Who does what

| Concern | Synora | CIPHER |
|---------|--------|--------|
| Microphone, VAD, STT | yes | no |
| TTS playback | yes | no |
| Barge-in (learner interrupts) | stop playback, send new request with same `session` | next request supersedes; history keeps the interrupted turn |
| Session identity | picks stable `session` string | keys history/state by it |
| Reply wording | no | persona + sanitizer |
| Timeouts/retry UX | speaks the fallback `text` | returns status and fallback `text` |
| Process lifecycle | spawns, restarts on crash | exits cleanly on EOF |

There is no request cancellation in v1: a barge-in cannot abort a running
generation, it only makes Synora ignore that response (see risks).

### 3.5 Config

New keys in `cipher.conf` (parsed in `src/config.cpp`, defaults in code):
`ollama_model` (default `qwen2.5:3b`), `tutor_max_turns` (6),
`tutor_max_reply_bytes` (600), `tutor_timeout_seconds` (30).

## 4. Test plan

No live model in CI. All tests use `ScriptedBackend` (pattern from
`tests/test_ask_commands.cpp`) and a stream-driven serve loop (istream/ostream
injected, so no process spawning).

| Area | Cases |
|------|-------|
| Protocol | valid round trip; id echoed; malformed JSON; missing field; blank line; EOF; non-ASCII; every status value |
| History | turn cap drops oldest; byte cap; system prompt and current turn never dropped; session isolation; LRU eviction |
| Persona | prompt contains persona; sanitizer strips markdown; truncation on sentence boundary |
| Memory | state written only when allowed; `memory_deny` blocks; utterances never written |
| Regression | REPL behavior unchanged without `--serve` (existing suites stay green) |
| Real model | `tests/*_real_validation.cpp` style, opt-in, run by the owner locally, result recorded in `docs/PROJECT_STATE.md` |

## 5. Slices and schedule

Each slice is one small PR with its own tests; owner merges.

| Slice | Content | Acceptance |
|-------|---------|------------|
| S1 | `--serve` loop, protocol, statuses, `ollama_model` key | scripted round-trip tests pass; REPL tests unchanged; stdout has only protocol lines |
| S2 | `ConversationHistory`, enforce `max_history_turns`/`max_context_bytes` | cap tests pass; deferred budget item closed in docs |
| S3 | persona prompt, sanitizer, tutor state in memory | sanitizer and permission tests pass; no free text persisted |
| S4 | hardening: LRU sessions, `busy`, timeouts, config keys | fault tests (backend down, timeout) return speakable text |
| S5 | `integrations/synora/` mock client + contract doc, real-model check | mock client drives serve end to end; owner records real `qwen2.5:3b` latency and quality |
| S6 | optional cloud fallback via loopback proxy, off by default (`docs/CLOUD_FALLBACK.md`) | scripted-backend tests only, no live call in CI; starts only after the owner approvals in CLOUD_FALLBACK.md section 6 |

| Week | Dates | Work |
|------|-------|------|
| 1 | 2026-11-30 to 12-06 | S1 |
| 2 | 12-07 to 12-13 | S2 |
| 3 | 12-14 to 12-20 | S3 |
| 4 | 12-21 to 12-27 | S4, S5 |
| S6 | unscheduled | owner-gated, outside the 12-29 deadline scope |
| buffer | 12-28, 12-29 | fixes, real-model run with Synora, no new scope |

Cut order if behind: (1) sample client in S5, (2) LRU and `busy` in S4,
(3) state persistence in S3 (keep in-process state), (4) sanitizer (Synora
strips markdown itself). S6 is outside the cut order: skipped unless the owner approves it.
Never cut: S1, history bounds, the REPL isolation
test, the real-model check.

## 6. Risks

| Risk | Mitigation |
|------|------------|
| 3B model gives weak or rambling tutoring | tight persona, reply cap; allow a different `ollama_model` |
| Latency on 8 GB hardware hurts voice feel | short history, reply cap; measure in S5 |
| Synora does not behave as assumed (no stdin pipes) | protocol is transport-neutral; loopback adapter is a later slice, needs owner decision |
| No cancellation, barge-in wastes a generation | accept in v1; revisit with streaming |
| Stateless `/api/generate` re-sends history each turn | bounded by 3.3; chat endpoint is a later option |
| Learner speech is private | no persistence of utterances, `memory_deny` honored, logs omit text |
| `EventMessage` pressure to add audio | explicitly out of scope; revisit under ROADMAP voice path |
| Memory file contention with a concurrent REPL | serve mode writes only small state keys; document single-owner use |
