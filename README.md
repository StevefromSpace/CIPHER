# CIPHER

**CIPHER** stands for **Contextual Intelligence Platform for Home, Enterprise & Research**.

CIPHER is a long-term, local-first assistant platform intended to grow through small, testable milestones. The core architecture is designed to remain under our control and not require any single AI company, cloud service, model, or framework to operate.

> Build it so that no single company, model, or generation of technology can determine its future.

## Current milestone: v1.0.0

CIPHER v1.0.0 is a local-first assistant loop: a configured local model can ask for governed tools, CIPHER checks and confirms each call, and the result goes back to the model. Configuration and diagnostics from v0.2 remain. See `docs/V1_ASSISTANT_LOOP.md` for the loop and its limits.

Earlier milestones added configuration and diagnostics (v0.2). Config and logging:

- An optional `cipher.conf` configuration file (key = value format).
- A structured logger with four levels: `debug`, `info`, `warn`, `error`.
- Log output to stderr (always) and an optional log file (configurable).
- Clear error messages when the configuration file contains mistakes.
- Sensible defaults when no configuration file is present.

Persistent memory is available as opt-in REPL commands (set `memory_file` in `cipher.conf`). assistant mode (opt-in, `docs/QUICKSTART.md`): a voice front-end (`scripts/cipher.bat`), a router that hands hard or unanswerable requests to Claude through the `claude` CLI, and local abilities (time, remember/forget, notes, read-only files). What is still not implemented: computer control, autonomous planning, general network access, a Codex/OpenAI fallback. Local inference runs only through a configured loopback Ollama or an in-process llama.cpp model.

## Configuration

CIPHER reads `cipher.conf` from the directory where it is launched. The file is optional — if it is absent, defaults are used and startup continues normally.

Copy the example file to get started:

```
# Windows
copy cipher.conf.example cipher.conf

# Linux / macOS
cp cipher.conf.example cipher.conf
```

Then edit `cipher.conf`. Available settings:

| Key         | Values                          | Default | Description                              |
|-------------|---------------------------------|---------|------------------------------------------|
| `log_level` | `debug`, `info`, `warn`, `error`| `info`  | Minimum severity level to log            |
| `log_file`  | any file path, or empty         | (empty) | Optional log file; empty = stderr only   |
| `notes_dir` | any folder path, or empty      | (empty) | Folder for markdown notes (Obsidian-vault compatible); empty = off. `note <text>` writes one (secrets redacted, 64 KiB cap) |

**Example cipher.conf:**
```
# Show all messages including internal state changes
log_level = debug

# Write log messages to a file as well as stderr
log_file = cipher.log
```

**Rules:**
- Lines beginning with `#` are comments.
- Blank lines are ignored.
- Unknown keys are rejected with an error message — fix the typo and restart.
- Configuration errors stop startup; CIPHER does not silently fall back.
- `cipher.conf` is excluded from Git (see `.gitignore`). `cipher.conf.example` is tracked.
- **Never store passwords, API keys, or tokens in `cipher.conf`.**

## Logging

Log lines are written to stderr by default. Format:

```
2026-10-15 13:00:00 [INFO ] CIPHER v0.2.0 starting
2026-10-15 13:00:00 [DEBUG] Configuration loaded (log_level=debug)
2026-10-15 13:01:23 [INFO ] CIPHER session ended (user request)
2026-10-15 13:01:23 [INFO ] CIPHER shutdown complete
```

To also write to a file, set `log_file` in `cipher.conf`. CIPHER appends to the file on every run; rotate or delete it manually when it grows large.

## Build

Required: a C++17 compiler and CMake 3.16 or newer. No third-party libraries or package managers are needed.

### Windows (PowerShell)

Configure, build, and test out of source in one step (the same steps CI runs):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\verify.ps1
```

The script builds Release with Ninja into `%LOCALAPPDATA%\cipher-build-ninja` (pass `-BuildDir` to change). If `cl.exe` is not on `PATH` it loads `vcvars64.bat` from VS 2022 Build Tools; it needs `cmake` and `ctest` on `PATH`. See `docs/RESET_RECOVERY.md` section 3.

Run the program from the build directory:

```powershell
%LOCALAPPDATA%\cipher-build-ninja\cipher.exe
```

For a voice app, `cipher --serve` runs a JSON-lines loop on stdin/stdout instead of the REPL: send `{"id":"1","text":"hi"}`, get `{"id":"1","text":"...","status":"ok"}` (statuses: `ok`, `bad_request`, `too_long`, `busy`, `timeout`, `backend_unavailable`). Optional request fields `session`, `topic`, `level`; replies use a spoken tutor persona with bounded in-process history. Needs `ollama_port` or `llama_model_path` set, else every request answers `backend_unavailable`. Config keys: `ollama_model`, `serve_profile`, `tutor_max_turns`, `tutor_max_reply_bytes`, `tutor_timeout_seconds` (see `cipher.conf.example`). Optional router (off by default, `docs/ASSISTANT_PLAN.md` P1): `router=on` with `frontier_port`, `frontier_model`, `frontier_key_env` (NAME of the environment variable holding the key, default `CIPHER_FRONTIER_API_KEY`) and caps `frontier_max_requests_session`/`_day`, `frontier_max_bytes_session`/`_day`. Long, hard or tool-heavy requests go to an OpenAI-compatible proxy on 127.0.0.1; anything else, or any frontier failure or cap, stays local; such replies carry `"source":"frontier"`. Bad router config stops startup. Contract: `docs/CIPHER_API.md`. Handover notes: `docs/HANDOFF.md`.

Browser dashboard (stdlib Python, loopback only): `python -m integrations.dashboard.server --cipher <path\to\cipher.exe> [--config <path\to\cipher.conf>] [--port 0]`, then open the printed `http://127.0.0.1:<port>/`.

See `docs/DEVELOPMENT.md` for the full development workflow.

### Linux / macOS

```bash
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
./build/cipher
```

## Voice assistant quickstart

1. Build the executable: `cmake -S . -B build` then `cmake --build build` (produces `cipher.exe` in the build directory).
2. Write a file named exactly `cipher.conf` (see `cipher.conf.example`) with at least:
   ```
   llama_model_path=<path to your .gguf file>   # recommended local runtime (build with -DCIPHER_WITH_LLAMA=ON)
   # optional alternative to llama_model_path: ollama_port=11434 and ollama_model=<your model>
   serve_profile=assistant
   serve_warmup=true
   ```
3. Run the voice front end. `--wake` is push-to-talk, not a wake word: press Enter, then speak.
   ```powershell
   python -m integrations.voice --cipher <path\to\cipher.exe> --config <path\to\cipher.conf> --wake
   ```
   `--config` must point to a file named exactly `cipher.conf`; CIPHER runs in that file's folder and reads it from there.
4. Use headphones, otherwise the microphone hears the spoken reply. If STT or TTS fails, the adapter's last error is printed once on exit.

Verified on real mic+speaker 2026-11-30: replies ~10 s end to end with qwen2.5:3b on 8 GB RAM; barge-in/stop phrase not yet reported.

`--text-mode` runs without audio libraries. Setup details: `docs/VOICE_SETUP.md`. Design: `docs/VOICE_FRONTEND.md`.

## Project structure

```text
CIPHER/
├── CMakeLists.txt
├── cipher.conf.example    ← Copy to cipher.conf and edit
├── include/cipher/        ← Public interfaces
│   ├── cipher_core.hpp
│   ├── config.hpp         ← Configuration subsystem (v0.2)
│   ├── logger.hpp         ← Logger (v0.2)
│   └── version.hpp.in     ← Version template (CMake generated)
├── src/                   ← Implementation
│   ├── main.cpp
│   ├── cipher_core.cpp
│   ├── config.cpp         ← (v0.2)
│   └── logger.cpp         ← (v0.2)
├── tests/                 ← Dependency-free tests
│   ├── test_cipher_core.cpp
│   ├── test_config.cpp    ← (v0.2)
│   └── test_logger.cpp    ← (v0.2)
└── docs/                  ← Architecture, decisions, state, roadmap, and vision
    ├── ARCHITECTURE.md    ← Component boundaries and system design
    ├── DECISIONS.md       ← Durable engineering and architectural decisions
    ├── PROJECT_STATE.md   ← Current authoritative baseline and status
    ├── ROADMAP.md         ← Milestones and progress tracking
    └── VISION.md          ← Founding principles and long-term vision
```

## Principles

1. **Local-first:** keep core operation possible without a cloud connection.
2. **Provider independence:** integrations can be optional adapters, never the authority over the architecture.
3. **Replaceable components:** keep clear boundaries around the runtime, storage, tools, and interface.
4. **Portable data:** use documented formats and provide export paths before data becomes difficult to move.
5. **Security by design:** tools receive explicit permissions; high-risk actions require approval.
6. **Test before change:** upgrades must pass tests and preserve a rollback path.
7. **Understand what we build:** use AI-assisted development, but review and learn from every core component.

## Instructions for Future AI Coding Agents

To maintain continuity across different models, sessions, and tools, every AI coding assistant working on CIPHER must follow these rules:

1. **Read context before editing:** Always read [`docs/PROJECT_STATE.md`](docs/PROJECT_STATE.md), [`docs/DECISIONS.md`](docs/DECISIONS.md), [`docs/VISION.md`](docs/VISION.md), and [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) before modifying code.
2. **Verify live Git state:** Always run `git status`, `git branch --show-current`, and check remote synchronization instead of assuming a previous conversation report is current.
3. **Update state on milestones:** Update [`docs/PROJECT_STATE.md`](docs/PROJECT_STATE.md) whenever a significant, verified milestone or baseline change is achieved.
4. **Record durable architectural choices:** When new long-term technical or design choices are made, document them in [`docs/DECISIONS.md`](docs/DECISIONS.md).
5. **Distinguish local from remote results:** Clearly separate local build/test results from remote GitHub Actions CI outcomes.
6. **Integrity in reporting:** Never fabricate build results, test outcomes, commit hashes, or successful pushes.
7. **Preserve history:** Never overwrite uncommitted user work or rewrite Git history to hide mistakes.
8. **Keep documentation lean:** Do not invent new documentation frameworks or add unnecessary files to the repository.

## Development status

This project is experimental and under active development. Do not use it to control important systems or handle secrets. The core has no system-control or general network access. The only network use is a loopback Ollama endpoint when `ollama_port` is set (optional). The in-process llama.cpp backend (`llama_model_path`) uses no network.
