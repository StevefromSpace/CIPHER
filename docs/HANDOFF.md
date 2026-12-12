# CIPHER Handoff (for Codex, by 2026-12-18)

Written 2026-11-30. Canonical state stays in `docs/PROJECT_STATE.md`,
`docs/DECISIONS.md`, `docs/ROADMAP.md`. This file is the entry point and the
list of what is open. If it disagrees with code, the code wins; fix this file.

## 1. Repo state

- Coding preview (abilities #5, DECISIONS 33): `cipher preview <folder> "<task>"`, `src/orchestration/coding_preview.cpp`; diff only, never commits or pushes; tested with a scripted agent, no live agent run (needs owner approval).
- Repo: `StevefromSpace/CIPHER`, default branch `main`.
- Current `main` SHA: `b8bcf6f` (merge of PR #183), CI 5/5 green, local verify 42/42, 2026-12-12. Since #177:
  abilities board and DECISIONS 33 (#179); own wake-word detector (#180); system status, reminders,
  open apps (#181); coding preview (#182); own web search, opt-in, Windows only (#183).
- Before that: `8fdba46` (merge of PR #177). #176 refuses over-cap CLI prompts
  before charging and logs usage-write failures (audit L2/L4); #177 refuses NTFS alias paths (audit P12).
- Before that: `57566b9` (merge of PR #174), local verify 42/42. Since #169:
  Ollama removed and llama.cpp default ON (#171, DECISIONS 32); security audit 2026-12-12 recorded in
  `docs/SECURITY_AUDIT_2026-12-12.md`, ungated fixes merged (#172 pipeline secret/protected-path gate, #173 Python
  and launcher hardening, #174 serve/abilities/CLI hardening incl. LRU session eviction).
- Before that: `1104600` (merge of PR #167), CI 5/5 green. Local verify 44/44 with
  `scripts/verify.ps1 -Llama` on the #169 branch, 2026-12-12. Since #162: Codex agent fix (#165) and both live Codex
  checks passed (see `docs/CODING_AGENT_PLAN.md`); no Ollama required (#167 docs, #168 voice doctor, #169
  frontier-only router + llama.cpp launcher preset + `verify.ps1 -Llama`, DECISIONS 31). In-process Qwen2.5-3B
  Q4_K_M: loads in 8 s, cipher.exe peak about 2.2 GB.
- Previous verified `main` SHA: `3bdedcc` (merge of PR #162), 43/43, 2026-12-12. Earlier: `42d2784` (#149), 41/41, 2026-12-10. Since #145: README refresh (#146), persistent frontier day caps and no warmup
  frontier call (#147), `job show --json` escaping (#148), voice `--mic-device` and selftest device list (#149).
  Since then (2026-12-10/11): shared atomic write with fsync closes L4 (#152); Codex as frontier
  `frontier_transport=codex_cli` (#153) and as pipeline agent `orchestration_agent=codex` (#155); coding-agent
  plan `docs/CODING_AGENT_PLAN.md` (#154); rename Jarvis -> CIPHER with old keys still accepted (#157);
  refactors #156, #158-#162 (no behaviour change).
  L3/L7 have no written record.
  Owner's mic read 0% on every default device on 2026-12-10 (OS-level mute suspected).
  Docs-only PRs may sit on top; check `git log origin/main` and
  `docs/PROJECT_STATE.md` section 1 for the newest verified SHA.
- Released: tag `v1.0.0` only. No other tags or releases.
- Built since v1.0.0: Synora serve mode S1-S5 (`cipher --serve`, tutor
  profile, `ConversationHistory`, `busy`/`timeout`, Python mock client in
  `integrations/synora/`). Design-only: S6 cloud fallback.
- Decisions to know: DECISIONS 23 (no `LICENSE` for now), 26 (optional cloud
  fallback, off by default), 27 (no C++ to Rust rewrite; Rust only modular
  where justified).

## 2. Build and verify

- Windows: `powershell -ExecutionPolicy Bypass -File scripts/verify.ps1`
  (Release, Ninja, out of source in `%LOCALAPPDATA%\cipher-build-ninja`;
  `-BuildDir <dir>` to use another; needs `cmake`, `ctest`, VS 2022 Build
  Tools). Takes a few minutes including build, tests about 47 s.
- Linux/macOS: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release`,
  `cmake --build build`, `ctest --test-dir build --output-on-failure`.
- `-DCIPHER_WITH_LLAMA=ON` adds `cipher_llama_tests` (downloads llama.cpp,
  CI only normally).
- Python adapter tests run in CI (job below), not by `verify.ps1`.
- Report real results only (AGENTS.md: local, CI and live are different).

## 3. Merge flow and CI

- Branch from `main` (or the stack parent), one worktree per stream, conventional
  commits, PR linked to an issue where one exists. AGENTS.md says Draft PRs by
  default; the owner has asked for non-draft PRs on docs handoff work, follow
  the owner's instruction per task.
- Watch checks: `gh pr checks <n> --watch`.
- CI jobs (`.github/workflows/ci.yml`): `Build & Test (ubuntu-24.04 /
  windows-2022)`, `llama.cpp Runtime (matrix)`, `Assistant Adapters & Pipeline
  Tests (Python)`. The final commit needs a green run for its exact SHA.
- The owner merges. Agents do not merge, push to `main`, or force-push
  (`--force-with-lease` with explicit SHA only, on own branches).

## 4. Hard rules

- No `LICENSE` file (ADR 23, owner deferred).
- No tags or releases without the owner.
- No paid or billed model calls without the owner. Issue #7 needs one billed
  probe and is deferred for that reason.
- No new dependencies. nlohmann/json 3.11.3 is vendored and enough.
- TDD: failing test first; scripted backends (`ScriptedBackend`), never a live
  model or network in CI.
- Isolated worktrees, one writer per file set.
- Local-first and provider-independent (AGENTS.md directives). Cloud only as
  the optional, off-by-default S6 design.
- Do not report a check as passing unless it ran.

## 5. Pending owner decisions (mark WAITING_FOR_OWNER, continue other work)

1. LICENSE (ADR 23: deferred; nothing to do until the owner decides).
2. v1.0.1 tag (and release notes) covering the Synora work. Not created.
3. S6 cloud fallback (`docs/CLOUD_FALLBACK.md` section 6):
   - transport (loopback proxy design vs alternative);
   - provider and proxy, and whether learner transcripts may leave the machine
     (consent, learner age);
   - spend budget and cap values;
   - permission for the first live manual call;
   - whether to persist a day counter;
   - any default-on plan (design says no).
4. A bigger local model (for example `qwen2.5-coder:7b`) for tutoring and for
   the local executor. `qwen2.5:3b` failed 3 of 3 manual docs-job runs
   (`docs/PHASE_C_LOCAL_EXECUTOR.md`). Needs the owner to install and approve.
5. Issue #8, Hermes adapter: deferred, fail-closed, Hermes not installed.
6. Optional loopback HTTP wrapper over `--serve`: new network listener, needs
   an owner decision. Not built.

## 6. Known limits and shortcuts

- Serve tracked state (topic/level per session) is capped at 64 sessions and
  wipes everything at the cap (`kMaxTrackedSessions`, `src/serve_mode.cpp`).
  History itself is real LRU with 4 sessions.
- `ServeGate` is a process-wide flag; one serve loop per process only.
- No "set topic" utterance parsing; the client sends `topic`/`level` fields.
- `serve_profile=assistant` (general voice persona) exists beside `tutor`; its empty-reply
  fallback is a small branch in `src/serve_mode.cpp` driven by `ServeProfile::empty_reply`.
- Tutor memory notes use category `general` (not `preference`).
- No cancellation: a barge-in lets the running generation finish; the client
  ignores that response by `id`.
- `ContextBudget` `max_context_bytes` / `max_history_turns` are enforced only
  through `ConversationHistory::build_prompt()` (serve mode), not for REPL `ask`.
- Stateless Ollama `/api/generate` re-sends history each turn.
- Real-model latency and quality of serve mode have NOT been measured
  (tests use scripted backends only).
- llama.cpp backend is CPU-only, whole answers, no streaming.
- POSIX process-tree termination is best effort (Issue #6).
- Windows ACL-denial path for memory is unexercised.

## 6b. CIPHER P1 router (frontier optional)

`router=on` wraps the serve backend in `RouterBackend` (`src/router_backend.cpp`) and `FrontierBackend` (`src/frontier_backend.cpp`). Off by default; startup fails closed on bad config or a missing key env var. Tested with fake transports; a live end-to-end call through the `claude` CLI worked on 2026-12-08 (`source: frontier`); see `docs/QUICKSTART.md`. The CLI transport passes lean flags (`--setting-sources "" --disable-slash-commands --strict-mcp-config --system-prompt ...`): without them each call loaded ~86K tokens ($0.69); with them ~7.7K tokens ($0.0015 on haiku). When the local model is down, the frontier answers every non-`local_only` request. Limits: routing is keyword/length heuristics; session counters are in memory; day counters too unless `frontier_usage_file` is set (the launcher preset sets it), in which case they survive restarts and a damaged file refuses frontier calls; the key goes in an `Authorization` header over loopback to a proxy the owner runs. Opt-in `frontier_transport = claude_cli` (`src/claude_cli_transport.cpp`) runs `claude -p --tools ""` via `SystemProcessRunner` instead of the proxy; verified live 2026-12-08 and 2026-12-09. Using a subscription plan through the `claude` CLI may be subject to the provider's terms; the owner has not yet confirmed they allow it. Owner still decides P2+ (`docs/ASSISTANT_PLAN.md`).

## 7. Next actions

1. Run a real Qwen2.5-3B (and, once approved, a 7B) check of
   `cipher --serve` with `llama_model_path` set: record first-reply latency and a
   few tutor replies in `docs/PROJECT_STATE.md`. Opt-in, local, no CI.
2. S6 implementation only after owner approvals in section 5.3: scripted
   tests first (`docs/CLOUD_FALLBACK.md` acceptance list), adds the `source`
   field in `docs/CIPHER_API.md`.
3. Loopback HTTP wrapper: only after owner decision; keep it a thin wrapper
   over the same JSON contract.
4. ContextBudget details: decide whether REPL `ask` should also use
   `ConversationHistory`. (64-session LRU eviction done in #174.)
5. Rust: only modular and justified per DECISIONS 27; no rewrite.
6. Keep `docs/PROJECT_STATE.md` SHA and test count current after each merge.
7. Voice assistant: concept only, not built, no owner approval implied:
   `docs/VOICE_CONCEPT.md`.
8. assistant mode (DECISIONS 28): frontier-optional router (P1), notes export (P2), dashboard (P3) and the claude CLI transport are merged and working; voice (P4) has a one-command launcher (`scripts/cipher.bat`; audio path unverified on hardware) and opt-in local abilities (`cipher_abilities=on`: time, remember/forget, notes, read-only file in `cipher_files_dir`; `src/abilities.cpp`). The CLI persona keeps the model from naming itself (`kClaudeCliPersona`). Owner items (provider terms for subscription CLI use, spend caps) in `docs/ASSISTANT_PLAN.md` section 6.
