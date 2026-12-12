# CIPHER API: `cipher --serve`

Status: canonical, client-agnostic contract for the serve mode. Any client
(a voice app, a script, a test harness) may use it. Client-specific details
live in their own documents, e.g. `docs/SYNORA_CONTRACT.md` (Synora is one
client and one profile of this contract, not the contract itself).

Legend: **[built]** exists in `src/serve_mode.cpp` and related modules today
(S1-S5 merged); **[planned]** is designed but not implemented (only S6 cloud
fallback remains).

## 1. Transport

- `cipher --serve` reads requests from stdin and writes responses to stdout.
  One JSON object per line, UTF-8. **[built]**
- No sockets, no listener. The client spawns the process and talks over pipes. **[built]**
- stdout carries only protocol lines. Logs go to stderr. **[built]**
- Requests are handled sequentially in arrival order. **[built]**
- EOF on stdin ends the loop; the process exits 0. **[built]**
- Without `--serve` the REPL path is unchanged. **[built]**

## 2. Messages

Request:

```json
{"id":"7","session":"s1","text":"what is a fraction?"}
```

Response:

```json
{"id":"7","text":"A fraction is ...","status":"ok"}
```

| Field | Direction | Type | Rule |
|-------|-----------|------|------|
| `id` | both | string | Chosen by the client, unique per request. Echoed in the response. **[built]** |
| `session` | request | string | Stable per conversation. Keys in-process history (section 3). Optional, default `"default"`; empty string is `bad_request`. **[built]** |
| `source` | response | string, optional | `"frontier"` only when the optional router (`router=on`) answered from the frontier model (loopback proxy, or the local `claude` CLI when `frontier_transport = claude_cli`); absent for local replies. **[built]** |
| `topic` | request | string, optional | Tutor topic for the session, first 100 bytes, control characters become spaces. Non-string is `bad_request`. **[built]** |
| `level` | request | string, optional | `beginner`, `intermediate` or `advanced`; anything else (including empty) is `bad_request`. **[built]** |
| `text` | request | string | Non-blank UTF-8 prompt. Must be at most `max_prompt_bytes` (32768). **[built]** |
| `text` | response | string | Reply, or a speakable fallback sentence for non-`ok` statuses. **[built]** |
| `status` | response | string | One of the statuses in section 4. **[built]**, all seven. |
| `source` | response | string, optional | `"local"` or `"cloud"`. Not emitted yet. **[planned: S6, cloud fallback, off by default]** |

Rules:

- Exactly one response line per request line, carrying the same `id`.
- An unparseable line, or one without a string `id`, gets a `bad_request`. If
  the `id` cannot be read, the response carries `"id":""`. **[built]**
- Blank lines are skipped and produce no response. **[built]**
- A UTF-8 byte-order mark at the start of a line is stripped. **[built]**
- Clients must ignore unknown response fields.

## 3. Session semantics

- `session` identifies one conversation. The client chooses it and keeps it
  stable for the whole conversation.
- **[built]** Each request is wrapped in the tutor persona plus the session's
  `ConversationHistory` (bounded by `tutor_max_turns`, `max_context_bytes`
  and `max_prompt_bytes`; oldest turns dropped first, with a short
  "(Earlier conversation omitted.)" line added when they fit the budget; the system prompt and
  current utterance never dropped; over the ceiling fails closed as
  `too_long`). At most 4 sessions are kept, least recently used evicted.
  History is in-process only and never written to disk. Only `ok` turns are
  recorded.
- **[built]** `topic` and `level` are kept per session in process (tracked
  state for up to 64 sessions, then all tracked state is cleared: shortcut)
  and saved to memory as `tutor_<session>_topic` / `_level` (category
  `general`) when memory is enabled and policy allows. Utterances are not
  parsed for topic changes; the client sends `topic`.
- **[built]** Cancel (voice barge-in): the client sends
  `{"id":"7","session":"s1","cancel":true}`, where `id` is the id of the
  request to cancel (`session` is accepted and ignored). The cancelled
  request answers `status":"cancelled"`, is never appended to the session
  history, and the busy gate is freed. A cancel line gets no response of its
  own; a cancel for an `id` that is neither queued nor in flight is dropped.
  Input bounds: a line over 64 KiB is discarded and answered `too_long`; at
  most 64 requests wait in the queue, extra ones are answered `busy`; at most
  64 cancels are held, the oldest evicted first. Limit: the
  backend call cannot be interrupted. It runs on until it finishes or hits
  `tutor_timeout_seconds`, its result is dropped, and the next request waits
  for it before dispatching. Send the new request right after the cancel.

## 4. Statuses

| status | Meaning | `text` | Built? |
|--------|---------|--------|--------|
| `ok` | reply produced | the reply | **[built]** |
| `bad_request` | not JSON, not an object, `id` or `text` missing or not a string, or blank `text` | speakable apology | **[built]** |
| `too_long` | `text` larger than `max_prompt_bytes` | ask the user to shorten | **[built]** |
| `busy` | a request is already in flight (`ServeGate`) | "one moment" | **[built]** |
| `timeout` | backend exceeded `tutor_timeout_seconds` | speakable retry prompt | **[built]** |
| `cancelled` | the client cancelled this request (section 3) | "okay, stopped" | **[built]** |
| `backend_unavailable` | no backend, backend error, or any unexpected internal error | speakable fallback | **[built]** |

A backend timeout is `timeout`; any other backend failure, an empty
sanitized reply, or an internal error is `backend_unavailable`. Clients must treat any status other than `ok` as a
failure for that turn.

Clients must treat an unknown `status` as a protocol violation (section 6).

## 5. Config keys

Read from `cipher.conf` (parsed in `src/config.cpp`). Defaults are in code.

| Key | Default | Built? | Meaning |
|-----|---------|--------|---------|
| `ollama_model` | (none) | **[removed]** | Old key; setting it stops startup. Use `llama_model_path`. |
| `ollama_port` | (none) | **[removed]** | Old key; setting it stops startup. Use `llama_model_path`. |
| `max_prompt_bytes` | 32768 | **[built]**, fixed in `ContextBudget` | Largest accepted `text`. |
| `max_context_bytes` | 131072 | **[built]**, fixed in `ContextBudget` | Bound on history plus prompt. |
| `serve_profile` | `tutor` | **[built]** | Persona: `tutor` or `assistant` (general voice assistant: no topic/level wording; an empty sanitized reply returns status `ok` with "Sorry, I didn't catch an answer for that." instead of `backend_unavailable`). |
| `tutor_max_turns` | 6 | **[built]** | Turns kept per session, 1-20. |
| `tutor_max_reply_bytes` | 600 | **[built]** | Reply cap, cut on a sentence boundary, 50-4000. |
| `tutor_timeout_seconds` | 30 | **[built]** | Backend timeout that produces `timeout`, 1-300. |
| `serve_warmup` | true | **[built]** | At startup `--serve` sends one tiny throwaway prompt so the model is loaded before the first turn. Result ignored, never in history, bounded by the timeout, never fails startup. |
| `cipher_abilities` | off | **[built]** | `on`: some requests are answered locally with no model call and no history entry, status `ok`. Time/date ("what time is it", "what's the date"). With `memory_file`: "remember that ...", "what do you remember about ...", "forget ..." (deletes only when exactly one memory matches). Up to 3 memories sharing a word with the request are added to the prompt unless `memory_deny` blocks `share`. With `notes_dir`: "take a note ...", "read my notes about X" (first matching `.md`, at most 200 files scanned, 64 KiB each, redacted). With `cipher_files_dir`: "read file <path>". A disabled ability answers with the key to set. |
| `cipher_files_dir` | (empty) | **[built]** | Only folder "read file" may read: relative paths, no escape, memory file denied, 64 KiB cap, secrets redacted, reply cut to `tutor_max_reply_bytes`. Read-only; no writes, shell or network. Empty = off. |

## 6. Client obligations

- Spawn the process once and keep it for the run. Respawn it when it dies.
- Set a client-side timeout above the backend timeout.
- Validate every response line: valid JSON, expected `id`, string `text`,
  known `status`.
- After any protocol violation, timeout, or early exit, kill and respawn the
  process. A late reply would otherwise pair with the wrong request.
- Fall back to the client's own primary backend for that turn on any failure.

## 7. Voice and chat guidance

- CIPHER handles text only. It has no audio, no speech recognition, and no
  speech synthesis.
- The client does speech-to-text and text-to-speech. It passes CIPHER the
  transcript as `text` and speaks the returned `text`.
- Replies are plain text. Ask the backend for short spoken sentences, and let
  the client strip markdown if it needs to. The reply sanitizer is built (S3) and runs on every reply. It also removes code: fenced blocks, code-looking lines and sentences, and sentences that only announce code (\"Here's a simple script\"); if nothing speakable remains the reply is `backend_unavailable`.
- Barge-in is the client's job: stop playback, send the new request with the
  same `session`, and ignore older `id`s.

## 8. Failure handling

- The client treats any non-`ok` status, timeout, process exit, spawn failure,
  EOF, or invalid line as "use the primary backend for this turn".
- CIPHER never retries on the client's behalf. It reports one status per
  request.

## 9. Not covered here

- Real-model latency and quality. The owner records these in
  `docs/PROJECT_STATE.md`. Tests use scripted backends, not a live model.
- Client-side audio, VAD, and playback. Owned by each client.

## 10. Optional future: HTTP

Optional future: thin loopback HTTP wrapper over the same contract. Needs owner decision (new network listener). Not built.
