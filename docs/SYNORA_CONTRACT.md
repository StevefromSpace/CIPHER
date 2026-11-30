# Synora <-> CIPHER Serve Contract

**Canonical contract: `docs/CIPHER_API.md`.** This file is Synora's profile of
that generic API: one client among others. Where the two differ, `CIPHER_API.md`
wins.

CIPHER is an **optional alternative backend** for Synora's tutor. Synora's
PRIMARY model is always the default and the fallback. Design context:
`docs/SYNORA_TUTOR_INTEGRATION.md` (section 3.1). Reference mock client:
`integrations/synora/client.py`.

## Transport

Synora spawns `cipher --serve` and talks JSON Lines over stdin/stdout: one
JSON object per line, UTF-8, no sockets. stdout carries only protocol lines;
CIPHER logs go to stderr.

## Messages

Request: `{"id":"7","session":"s1","text":"what is a fraction?"}`
Response: `{"id":"7","text":"A fraction is ...","status":"ok","source":"local"}`

- `id` and `session` are strings; Synora picks a unique `id` per request and a
  stable `session` per learner conversation.
- `source` is optional: `"local"` or `"cloud"`. Absent or unknown means unknown.
- Exactly one response per request, echoing `id`. Requests are handled
  sequentially.

## Statuses

| status | Meaning | `text` |
|--------|---------|--------|
| `ok` | reply produced | tutor reply |
| `bad_request` | malformed JSON or missing field | speakable apology |
| `too_long` | input over `max_prompt_bytes` | ask learner to shorten |
| `busy` | a request is already in flight | "one moment" |
| `timeout` | backend exceeded `tutor_timeout_seconds` | speakable retry prompt |
| `backend_unavailable` | Ollama down or model missing | speakable fallback |

## Lifecycle

1. Synora spawns the process once and keeps it for the app run.
2. Synora closes stdin to stop it; CIPHER exits 0 on EOF.
3. If the process dies, Synora respawns it on the next request.

## Fallback rules (Synora must implement)

Use the PRIMARY model for that turn when any of these occur:

- status other than `ok` (the `text` may be spoken as a short bridge phrase);
- no response within Synora's own timeout (set it above `tutor_timeout_seconds`);
- process exit, spawn failure, or EOF before the response;
- a stdout line that is not valid JSON, or has the wrong `id`, a missing
  `text`, or an unknown `status`. After any protocol violation, kill and
  respawn the process: a late reply would otherwise pair with the wrong
  request.

The mock client returns `status="fallback"`, `use_primary=True` plus a
`reason` (`client_timeout`, `process_died`, `non_protocol_line`,
`protocol_violation`, `spawn_failed`) in these cases, and `use_primary=True`
also for every non-`ok` protocol status.

## Barge-in

CIPHER v1 has no cancellation. When the learner interrupts, Synora stops TTS
and sends a new request with the same `session`. The running generation
finishes and its response is ignored by id. If CIPHER answers `busy`, Synora
uses its primary model for that turn.

## What Synora implements

Microphone, VAD, STT, TTS playback, barge-in, `id`/`session` choice, process
spawn/respawn, request timeout, response validation, and the fallback above.
CIPHER implements persona, sanitizing, bounded history and the statuses.

## Not covered

Real `qwen2.5:3b` latency and quality are recorded by the owner in
`docs/PROJECT_STATE.md`; the mock tests use a fake process and no model.
