# Security audit — 2026-12-12

Read-only audit of main `6217c0f`, run by three reviewers in parallel: C++ trust boundaries (Opus, high effort), Python integrations and scripts (Sonnet, medium effort), and a secrets and dependency scan (Haiku, low effort). Findings come from reading the code. Nothing was executed. This file is the record. Fixes are linked from the status column as they merge.

Status values:
- **fixed**: merged.
- **owner**: changes a security boundary, so the owner decides.
- **open**: ungated, not yet fixed.
- **obsolete**: the code is gone.

## C++ (src/)

| ID | Sev | Finding | Status |
|----|-----|---------|--------|
| C1 | Critical | Coding pipeline pushes the branch before any secret or protected-path check. Codex's read-only sandbox can still read `~/.ssh` or `~/.codex/auth.json` and propose writing them into a docs file. The secret scanner missed OpenSSH keys and `gho_`/`sk-`/JWT tokens. | fixed (#172); push-after-review is **owner** |
| H1 | High | `integrations/` was writable by the agent, and the python QA profile imports test files from there, so agent-written Python runs on the host with the full environment. | fixed (#172) |
| M1 | Medium | Memory context is added to frontier prompts. The only filter is `memory_deny share`, which is empty by default. | partly fixed (#174: secrets redacted in remote prompts); whether memory goes to the frontier at all is **owner** |
| M2 | Medium | A serve client can store a `tutor_<session>_topic` memory entry that later comes back as "things the owner asked you to remember" in any session. Session count is unbounded. | fixed (#174) |
| M3 | Medium | The abilities file read protects only the memory file, not `cipher.log` or `cipher.conf`. | fixed (#174) |
| M4 | Medium | In serve mode the Codex transport can be asked to read files anywhere (whole-disk read-only sandbox). | **owner** |
| L1 | Low | The Claude orchestration executor lacks `--setting-sources ""`, `--strict-mcp-config` and `--disable-slash-commands`. | fixed (#174) |
| L2 | Low | The 32000-byte CLI prompt cap plus flags can exceed the Windows 32767-character command line, and usage is already charged. | fixed (#174: cap 24000; #176: over-cap prompt refused before it counts against the caps) |
| L3 | Low | Atomic-write temp file has a predictable name and plain truncating open. | fixed (#174) |
| L4 | Low | The usage-file lost update between processes is documented. A write failure in `record_received` is ignored. | write failure now logged (#176); the cross-process lost update stays documented |
| L5 | Low | Junction swap and hard links inside `cipher_files_dir` (needs write access to that folder). | fixed (hard links refused via `hard_link_count > 1`; junctions/reparse points checked on every path component) |
| L6 | Low | No `--` before the prompt in the Claude CLI transport (mitigated by leading `-` rejection). | fixed (#174) |
| L7 | Low | `find_codex_executable` falls back to a user-writable npm folder outside PATH. | not changed: `%APPDATA%/npm` is as user-writable as any user PATH entry, and removing the fallback stops Codex launching from a standard npm install. Owner may override. |
| L8 | Low | POSIX: the prompt in argv is visible in `/proc`. | open |
| L9 | Low | The 65th serve session clears every session's state. | fixed (#174) |

## Python and scripts

| ID | Sev | Finding | Status |
|----|-----|---------|--------|
| P1 | High | `tools/pipeline` verifier ran agent-plantable `build/*.exe` for docs-only diffs. | fixed (#173) |
| P2 | High | git runs inside an agent-writable worktree, so a planted `.git` pointer or config can run commands. | fixed (#173) |
| P3 | High | Agent-edited CMake runs at build time, before the owner gate. | **owner** (sandbox, or block CMake edits) |
| P4 | Medium | Verifier misclassifies quoted paths as docs-only. | fixed (#173) |
| P5 | Medium | `remove_worktree` and `git branch -D` accept too-wide paths and names. | fixed (#173) |
| P6 | Medium | `CIPHER_TEST_MODE=1` bypasses the owner commit prompt. | fixed (#173) |
| P7 | Medium | A cancel can be lost to a whole-record `save_job` overwrite. | fixed (#173) |
| P8 | Medium | Bare `powershell`/`piper` names resolve against the CWD (the repo root). | fixed (#173) |
| P9 | Medium | Doctor put `ollama_port` into a URL without validation. | obsolete (Ollama removed, #171) |
| P10 | Medium | Voice `--config` was not required to be named `cipher.conf`. | fixed (#173) |
| P11 | Medium | Launcher picked the first `cipher.exe` found recursively. | fixed (#173) |
| P12–P19 | Low | NTFS name variants in `validate_safety`; gate files are not write-restricted; unbounded reads; `get_job` swallows errors; `shell=True` paths; Whisper downloads by model name; `%*` in .bat files. | NTFS name variants fixed (#177, Python and C++ write-scope checks); `get_job` fixed (#173); `%*` in .bat, unbounded reads (the dashboard page and `cipher.conf`, both local files) and `shell=True` (config-only input) not changed, because each input already comes from the owner; gate-file write restriction (`tools/pipeline/`, `scripts/` in `validate_safety`) and Whisper model revision pinning (`PINNED_STT_REVISIONS` + `local_files_only`) fixed |

## Secrets and dependencies

- No secrets in the 275 tracked files.
- `ci.yml` had no `permissions:` block. Fixed in #171 (`contents: read`).
- GitHub Actions are pinned by tag, not SHA. Low risk; fixed (`.github/workflows/ci.yml` pinned to commit SHAs).
- llama.cpp is pinned with a URL hash. A GGUF file is parsed by native code, so load only models from a trusted source.
- `.gitignore` lacked `models/` and `frontier_usage*.txt`. Fixed in #171.
- `mcp>=1.0.0` is unpinned in requirements-dev. Low; fixed (`mcp==2.3.0` pinned in `requirements-dev.txt`).
