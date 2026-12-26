# CIPHER Handoff (for Codex and any next agent)

Written 2026-12-12 by the previous lead agent (Claude), when the owner paused this work.
The owner, StevefromSpace, decides architecture and anything in section 6. This file is
the starting point. Code and the other `docs/` files stay the authority; if they disagree
with this file, trust them and fix this file.

## 0. Read in this order

1. `AGENTS.md`: directives and the Autonomous Operation Policy.
2. This file.
3. `docs/PROJECT_STATE.md` (verified SHA and capabilities), `docs/DECISIONS.md`
   (1-33; never edit old entries, add new ones), `docs/ROADMAP.md` (abilities board near
   the end), `docs/ARCHITECTURE.md`, `docs/VISION.md`.
4. As needed: `docs/QUICKSTART.md` (user setup), `docs/CODING_AGENT_PLAN.md` (Codex
   pipeline, all items done), `docs/SECURITY_AUDIT_2026-12-12.md` (open items),
   `docs/VOICE_SETUP.md`, `docs/ASSISTANT_PLAN.md`, `docs/CIPHER_API.md`.

## 1. State now

- Repo `StevefromSpace/CIPHER`, branch `main`, SHA `f92ca85` (#184; code last changed at
  `b8bcf6f`, #183). CI 5/5 green; local verify 42/42 (`-NoLlama`) on 2026-12-12.
- No open PRs. Only release: tag `v1.0.0`. No `LICENSE` (DECISIONS 23).
- C++17 core (`cipher.exe`), Python integrations (`integrations/`), pipeline tools
  (`tools/pipeline/`). Vendored only: nlohmann/json 3.11.3 (`third_party/`). llama.cpp is
  fetched by CMake (`CIPHER_WITH_LLAMA`, default ON since DECISIONS 32).

What CIPHER does today:

| Area | Where | Notes |
|---|---|---|
| REPL assistant, memory, notes, tools | `src/cipher_core.cpp`, `src/memory.cpp`, `src/notes.cpp` | v1.0.0 loop |
| Local model | `src/llama_backend.cpp`, `llama_model_path` | in-process llama.cpp, CPU, Qwen2.5-3B Q4 GGUF recommended. Ollama was removed (#171) |
| Serve mode (JSON lines) | `src/serve_mode.cpp`, `docs/CIPHER_API.md` | used by voice, dashboard, Synora tutor; LRU 64 sessions |
| Router to a frontier model | `src/router_backend.cpp`, `src/frontier_backend.cpp` | `router=on`, off by default; transports `http`, `claude_cli`, `codex_cli`; caps 20/session and 100/day, persisted in `frontier_usage_file`, fail closed |
| Abilities (answered locally) | `src/abilities.cpp` + `system_status`, `reminders`, `apps`, `web_search` | DECISIONS 29 and 33; each opt-in by config key |
| Web search | `src/web_search.cpp` | own WinHTTP client, `https` + `{query}` only, no redirects, top 3 results, never sent to a model; POSIX says "not supported" |
| Voice | `integrations/voice/` | push-to-talk default; own wake-word detector `wake.py` (`--enroll-wake`, `--wake-word`); `--mic-device`; Whisper + Piper |
| Dashboard | `integrations/dashboard/` | text front-end over serve |
| Coding pipeline (`job`) | `src/orchestration/`, `docs/ORCHESTRATION_STATUS.md` | issue → research → edits in worktree → QA → PR; agents `claude`, `codex`, `local`; secret and protected-path gate before commit and push (#172) |
| Coding preview | `cipher preview <folder> "<task>"`, `src/orchestration/coding_preview.cpp` | throwaway worktree, prints diff, never commits or pushes; not run with a live agent |
| Launcher | `scripts/cipher.bat` / `scripts/cipher.ps1` (`jarvis.bat` is an alias) | writes a preset `cipher.conf` in `%USERPROFILE%\cipher-home` (or the older `cipher-jarvis` folder) |

Owner's machine: Windows 11, 8 GB RAM. Their config lives in
`%USERPROFILE%\cipher-jarvis\cipher.conf` with `llama_model_path` pointing at
`models\qwen2.5-3b-instruct-q4_k_m.gguf`; backup `cipher.conf.bak-2026-12-12`. Codex CLI
(`@openai/codex`) is installed and logged in. The microphone records silence (OS mute
suspected), so voice, wake word and spoken reminders are not verified with real speech.

## 2. Build, verify, CI

- Windows verify (the only accepted local check):
  `powershell -NoProfile -File scripts/verify.ps1 -NoLlama -BuildDir "$env:LOCALAPPDATA\cipher-build-<name>"`.
  Drop `-NoLlama` to include llama.cpp (slow, heavy). Set `CMAKE_BUILD_PARALLEL_LEVEL=2`.
- Linux: `cmake -S . -B build && cmake --build build && ctest --test-dir build --output-on-failure`.
- Python: `python -m unittest discover -s integrations` and
  `python -m unittest discover -s tools/pipeline/tests` (pipeline tests need a cmake
  `build/` dir; numpy-based wake tests skip without numpy).
- CI (`.github/workflows/ci.yml`), 5 required jobs: `Build & Test (ubuntu-24.04)`,
  `Build & Test (windows-2022)`, `llama.cpp Runtime (ubuntu-24.04)`,
  `llama.cpp Runtime (windows-2022)`, `Assistant Adapters & Pipeline Tests (Python)`.
  Keep these names.

## 3. How work was done (keep doing it)

- One branch and one git worktree per change; one PR per change; conventional commits.
- Merge flow the owner allowed for the previous lead: after all 5 checks pass,
  `gh pr update-branch N` if BEHIND, re-check, then `gh pr merge N --squash --delete-branch`.
  AGENTS.md's default is owner approval for merges; ask the owner which applies to you.
- TDD with fakes: scripted backends, fake process runners, injectable clocks and fetchers.
  No live model or network in tests.
- Report only what ran. Local, CI and live results are different things.

Practical lessons:
- Many files are CRLF. Edit them with tools that keep line endings (Python `newline=''`).
- 8 GB RAM: run only one C++ build at a time. Parallel MSVC builds get killed.
- A CMake build dir is tied to the source path of its worktree. Reuse the same worktree path
  for the same build dir, or use a fresh build dir.
- Several tests use fixed temp folders (for example `tests/test_notes.cpp`), so two verifies at
  once can collide. Run them one at a time.
- `gh` GraphQL is sometimes flaky. After `gh pr create`, confirm with `gh pr list --head <branch>`.
- A "use --admin" merge hint means the branch is BEHIND: update it, don't use admin.

## 4. Hard rules

- Local-first: nothing may require a cloud service. Frontier use is opt-in and capped.
- No new dependencies or packages without the owner. The owner prefers CIPHER's own code
  over third-party packages (that is why wake word and web search are home-made).
- No `LICENSE`, tags, releases, or deleting the owner's branches.
- No paid or billed model calls (Claude or Codex) without owner approval each time.
- No security-boundary changes without the owner: tool permissions, Codex sandbox scope,
  network listeners, PC control, sending email.
- New behaviour needs a test and a DECISIONS entry if it changes a boundary.

## 5. Plan: next work, in order

Safe without the owner:
1. ~~Clock-time reminders ("remind me at 5pm"), with an injectable clock; next occurrence rule.~~ **Done & merged (PR #186).**
2. ~~Dashboard polls `__due_reminders__` like voice does (15 s).~~ **Done & merged (PR #187).**
3. ~~Calendar step 1 (ability 6): read-only local `.ics` file (`cipher_calendar_file`), "what's on today/tomorrow". Own minimal parser, no package.~~ **Done & merged (PR #188).**
4. ~~Web search: parse one more JSON shape only if the owner names a service; snippet trimming at a sentence or word end.~~ **Snippet trimming done & merged (PR #189).**
5. ~~Audit open items in `docs/SECURITY_AUDIT_2026-12-12.md` (L5 junctions/hard links in `cipher_files_dir`, L8 POSIX argv visibility, gate-file write restriction, Whisper model pinning, Actions pinned by SHA) that are not owner-gated.~~ **L5, gate-file write restriction, Whisper pinning, Actions SHA pinning, and `mcp==2.3.0` pinning done & merged (PR #190).** **L8** (POSIX `/proc` argv visibility) remains open; fixing it requires adding stdin piping to `ProcessRunner` across Win32/POSIX.
6. ~~Real-model latency check of `cipher --serve` with the Qwen 3B GGUF; record numbers in `docs/PROJECT_STATE.md`.~~ **Done (2026-12-21):** `8.050 s` cold load + local ability, `3.890 s` first model turn, `5.215–5.294 s` warm short turns; recorded in `docs/PROJECT_STATE.md`.
7. Keep `docs/PROJECT_STATE.md`, this file and the ROADMAP board current after each merge.

Owner constraint (2026-12-21): **100% free / zero-cost operation only** — no paid APIs, no paid cloud services, and no paid Claude/Codex runs. All future abilities (e.g., local IMAP/Maildir email, local `.ics`/CalDAV calendar, Win32 PC control) must be free and local-first.

Needs the owner first:
- Email (read and draft only, never send) and the calendar provider: Google, Microsoft or IMAP.
- Live runs of `cipher preview` / `job` with Claude or Codex (paid).
- Interactive coding mode (an agent editing a folder in conversation): new boundary.
- PC control (ability 7) and smart home (ability 9): need a permission design.
- POSIX HTTPS client for web search (would need a library or a lot of own code).

## 6. Questions waiting for the owner

1. Calendar and email provider.
2. Approval for paid live coding runs, and a spend cap.
3. Whether Codex/Claude subscription use through their CLIs is within those providers' terms.
4. Interactive coding mode: build it, and when.
5. Merge rights for the next agent (merge on green, or owner merges).
6. LICENSE; tag `v1.0.1`; the 11 old branches; reading `cipher.conf` from the current
   directory (MED-4); memory sent to the frontier by default (audit M1); Codex read scope;
   push only after review; sandboxed QA.
7. Unmute the microphone in Windows so voice can be tested.

## 7. Known limits

- Routing is keyword/length heuristics. Frontier answers when the local model is missing.
- No cancellation of a running local generation; barge-in ignores the late reply by `id`.
- `ServeGate` allows one serve loop per process.
- llama.cpp: CPU only, whole answers, no streaming. Qwen 3B is weak at tool use and coding
  (DECISIONS 25); the `local` coding agent only edits docs and `*.md`.
- Web search: Windows only, Wikipedia JSON shape only, 600-byte replies cut snippets.
- Wake word: tested only with synthetic tones.
- Reminders: relative times only ("in 10 minutes"); voice polls, dashboard does not.
- POSIX code paths (system status, apps) compile in CI but are not exercised.
- POSIX process-tree termination is best effort (issue #6).

## 8. Longer-term future (from ROADMAP and VISION)

- Better local model once the hardware allows (7B), then a real local coding agent.
- Synora S6 cloud fallback (`docs/CLOUD_FALLBACK.md`), design only, owner decisions open.
- Loopback HTTP wrapper over `--serve` (owner decision).
- Planning, learning and self-improvement milestones in `docs/ROADMAP.md` "Later", each behind
  tests, narrow permissions and recovery paths.
- Rust only for modules where it clearly pays off (DECISIONS 27); no rewrite.
