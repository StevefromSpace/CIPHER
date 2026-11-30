# Optional Cloud Fallback for the Synora Tutor

Status: proposal, no code. Owner decision 2026-11-30 (recorded as
`docs/DECISIONS.md` section 26). Slice: S6 in `docs/SYNORA_TUTOR_INTEGRATION.md`.

## 1. Decision in one paragraph

CIPHER may call a hosted model, but only as a backup for the Synora tutor
(`--serve`), only after the local backend (Ollama or llama.cpp) has failed, and
only when the owner turned it on. Local stays primary. Off by default. With the
feature off, behavior and dependencies are exactly what they are today.

## 2. How it reconciles with the charter

| Rule | How this plan keeps it |
|------|------------------------|
| `docs/VISION.md` independence, DECISIONS 1 (no essential cloud dependence) | Default off. Core, REPL, `ask`, and tests never need it. The tutor works with it removed. |
| DECISIONS 1 "Future Intent": optional, swappable adapter behind an abstract interface | Implemented as an `IAssistantBackend` wrapper, never in core. |
| DECISIONS 3 (local runtime primary) | The local backend is always tried first. Cloud is never chosen for speed or quality. |
| `AGENTS.md` no new dependencies | No new library (see section 4). |
| `AGENTS.md` loopback-only integrations | CIPHER talks only to `127.0.0.1`. |
| No paid or live calls without owner budget | Off by default, hard caps, no live call in CI, owner sets a budget before first live use. |
| Secrets never in repo or logs | Key comes from an environment variable only. |

## 3. Behavior

Config keys (`cipher.conf`, parsed in `src/config.cpp`, defaults in code):

| Key | Default | Meaning |
|-----|---------|---------|
| `cloud_fallback` | `off` | `on` enables the feature |
| `cloud_port` | none | loopback port of the OpenAI-compatible proxy (required when on) |
| `cloud_model` | none | model name sent to the proxy (required when on) |
| `cloud_key_env` | `CIPHER_CLOUD_API_KEY` | NAME of the environment variable; the key is never a config value |
| `cloud_max_requests_session` / `cloud_max_requests_day` | 20 / 100 | request caps |
| `cloud_max_bytes_session` / `cloud_max_bytes_day` | 40000 / 200000 | bytes sent plus received caps |

Rules:

1. Trigger: only when the local backend returns `backend_unavailable` or
   `timeout`. Never on `ok`, `bad_request`, `too_long`, or `busy`.
2. Fails closed: `cloud_fallback=on` with a missing or empty key variable, no
   port, or no model makes startup fail with a clear config error. At runtime a
   cap hit or a cloud error returns the existing speakable local status
   (`backend_unavailable`), with no retry loop.
3. Serve protocol: responses produced by the cloud carry an extra field,
   `{"id":"7","text":"...","status":"ok","source":"cloud"}`. Local replies have
   no `source` field; existing clients are unaffected.
4. Privacy: cloud receives only the tutor system prompt, the bounded history
   built by S2, and the new utterance. No `cipher-memory` contents, no tool
   output. Nothing learner-related is persisted by this feature. Counters are
   integers in process memory per session and per day (day counter resets on
   restart; a persisted counter is out of scope).
5. Logging: the key is never logged; one log line per cloud use with byte
   counts only, no text.
6. Daily caps use the local calendar day.

## 4. Transport options (no new dependency)

| Option | Verdict | Reason |
|--------|---------|--------|
| (a) OS HTTPS: WinHTTP on Windows | rejected | Windows only. Linux has no OS HTTPS API; it needs libcurl or OpenSSL, a new dependency. Two code paths, TLS errors owned by us. |
| (b) Spawn `curl` or `claude` CLI via `src/orchestration/process_runner.cpp` | fallback | No new library and the spawn pattern exists. But the key must pass via argv (visible to other processes) or a temp file, the binary may be absent, CIPHER would call the internet directly (breaks loopback-only), and `claude` is an agent CLI, not a plain completion API. |
| (c) User-run OpenAI-compatible proxy on loopback | recommended | Reuses `loopback_http_request` and the Ollama adapter shape. CIPHER stays loopback-only with no TLS code. The owner picks and controls the proxy and provider; the real provider key can live only in the proxy's environment. |

Recommendation: (c). Cost: the owner must run and trust a proxy; CIPHER ships
none. CIPHER still sends a bearer value read from `cloud_key_env`, so the
missing-key check fails closed inside CIPHER; a proxy may ignore it.

## 5. Slice S6 (owner-gated; schedule in the integration doc)

Implementation (when approved): `CloudFallbackBackend`, an `IAssistantBackend`
wrapper holding a primary and a cloud backend, plus config keys and caps.

Acceptance tests, scripted backends only (`ScriptedBackend` from
`tests/test_ask_commands.cpp`), no network, no live call in CI:

1. Default config: primary down returns `backend_unavailable`; cloud never called.
2. `cloud_fallback=on`, primary `Unavailable`: scripted cloud reply returned,
   response has `"source":"cloud"`.
3. Same with primary `Timeout`: cloud used.
4. Primary `ok`: cloud call count 0, no `source` field.
5. Primary `too_long` or `busy`: cloud call count 0.
6. Key variable unset or empty, or port/model missing: config rejected at load.
7. Request cap hit (session, then day): cloud not called, speakable
   `backend_unavailable`, no crash.
8. Byte cap hit: same as 7.
9. Cloud scripted failure: speakable `backend_unavailable`, no retry storm.
10. Secret hygiene: with a sentinel key value, captured stdout, stderr, logger
    output, and the memory file never contain the sentinel or request text.
11. No host key exists, so a non-loopback cloud host cannot be configured.
12. Existing S1 to S5 tests unchanged.

Not in CI: a manual real call by the owner against a chosen proxy, recorded like
the C5 check in DECISIONS 25.

## 6. Needs owner approval before S6 code

1. Transport choice (c), or an alternative.
2. Provider and proxy, and whether learner speech transcripts may leave the
   machine (consent, age of learners).
3. Spend budget and the cap values in section 3.
4. Permission for the first live manual call.
5. Whether a persisted day counter is wanted.
6. Any plan to enable it by default. This plan says no.
