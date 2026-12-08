# Jarvis Plan: Local-First, Frontier-Optional

Status: P1 (router plus frontier backend) implemented, off by default, tested with fake
transports only; P2 (notes) and P3 (dashboard) built; P4 is proposal. Owner decision 2026-12-08, recorded as
`docs/DECISIONS.md` section 28. Does not touch `docs/MODEL_PLAN.md`.

## 1. Goal

A Jarvis-style assistant that works today on limited hardware by optionally
borrowing a frontier model (Claude or OpenAI-compatible), and moves to a local
model as hardware improves. Local stays the default and the offline fallback.
Off by default; with it off, behavior and dependencies are what they are today.

## 2. Phases

Each phase is its own issue, test first, scripted backends, no live call in CI.

| Phase | Content | Exit check |
|-------|---------|-----------|
| P1 | Router plus frontier backend. Default route is local. Budget cap. | Scripted-backend tests: routing rules, caps, fallback, secret hygiene. |
| P2 | Notes export: plans and reports written as plain markdown files into a configurable vault folder. No Obsidian API. | Tests write to a temp dir; path validated; no write outside the folder. | **Status: implemented (`notes_dir`, `note <text>`, `src/notes.cpp`). Orchestration-result and tutor-summary hooks not yet wired.**
| P3 | Static browser dashboard over a loopback HTTP wrapper of `cipher --serve`. No new dependencies. | Wrapper is a thin shell over the same JSON contract; binds `127.0.0.1` only. Built as `integrations/dashboard` (stdlib Python, no C++ listener). |
| P4 | Resume voice: Kokoro TTS adapter added; Whisper STT already exists. | Adapter mock-first; no live model in CI. |

## 3. Mapping to existing components

| Need | Existing piece |
|------|----------------|
| Request loop, statuses, history | `src/serve_mode.cpp` (`cipher --serve`) |
| Voice front-end, STT | `integrations/voice` (Whisper STT exists) |
| Calling Claude as a process | orchestration claude executor: `src/orchestration/claude_executor.cpp`, `src/orchestration/process_runner.cpp` |
| Assistant backend seam | `IAssistantBackend`; `src/openclaw_backend.cpp` is the closest example of a swappable backend |
| Loopback HTTP client | `loopback_http_request` and the Ollama adapter (see `docs/CLOUD_FALLBACK.md` section 4) |
| Durable notes and context | memory store (`cipher_memory`), kept separate from what leaves the machine |

## 4. Router rule sketch

Order of evaluation, first match wins:

1. Router off or frontier not configured: local.
2. Frontier unreachable, errored, or any cap hit: local (speakable local status if local also fails; no retry loop).
3. Short or simple request (under a configured byte threshold, no tools): local.
4. Hard, long, or tool-heavy request: frontier.
5. Otherwise: local.

Thresholds are config values with defaults in code. Replies from the frontier
are marked (as `source` in the serve protocol, per decision 26). Tool calls from
any backend go through the existing permission tiers unchanged. Migration: when
the local model is good enough, change the router default to local; no API change.

### 4a. `claude` CLI transport (built, opt-in)

`frontier_transport = claude_cli` (default `http`) makes the frontier call run the local `claude -p --tools "" --output-format json` through the existing process runner (hard timeout and tree kill, 64 KiB output cap) instead of a loopback proxy, so an existing Claude Code login can serve as the frontier model. It needs `router = on` and a local backend, but no `frontier_port` or key; `frontier_model` is optional and passed as `--model`. No tools are enabled and no permission flags are set. Caps, fallback to local and byte-count-only logging are the same as for `http`. Never exercised live: tests use a fake runner. Using a subscription plan through the `claude` CLI may be subject to the provider's terms; the owner must confirm they allow it before the first live use.

## 5. Risks

- Plan usage spend: automated use burns a subscription quota or API budget. Hard request and byte caps, owner-set budget.
- Rate limits and terms: whether automating a subscription CLI (`claude`, Codex plan) is allowed by the provider's terms is UNVERIFIED. Must be checked by the owner before first live use.
- Privacy: text sent to a frontier model leaves the machine. What is sent must be configurable (system prompt, bounded history, utterance; never `cipher-memory` contents or tool output by default). Logging is by byte count only, never text.
- Secrets: keys from environment variables only; never in `cipher.conf`, repo, or logs.
- Transport: a spawned CLI passes secrets and prompts differently from a loopback proxy; see `docs/CLOUD_FALLBACK.md` section 4 for the tradeoffs.
- Scope creep: P2 to P4 are separate from the router and each needs its own approval.

## 6. Open owner items (WAITING_FOR_OWNER)

1. Transport: `claude` CLI, Codex plan, or loopback OpenAI-compatible proxy (or a mix).
2. Confirm provider terms allow the chosen automation.
3. Budget and cap values; permission for the first live manual call.
4. What text may leave the machine (utterances, history, notes, tool output).
5. Router thresholds for "hard, long, tool-heavy".
6. Vault folder location for P2; whether P3 and P4 start now.
7. Whether router mode gets a persisted spend counter.
