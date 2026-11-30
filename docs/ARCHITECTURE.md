# Architecture

## v0.2 logical layout

```text
User
  |
  v
Terminal interface (src/main.cpp)
  |
  +-- loads Config via ConfigParser
  |
  +-- initialises Logger using Config
  |
  v
CIPHER Core (include/cipher/cipher_core.hpp, src/cipher_core.cpp)
  |
  +-- command parsing and responses
  |   (no dependency on Config or Logger)

Config subsystem (include/cipher/config.hpp, src/config.cpp)
  +-- reads cipher.conf (optional key=value file)
  +-- returns Config struct or list of errors
  +-- no dependency on Core or Logger

Logger (include/cipher/logger.hpp, src/logger.cpp)
  +-- writes timestamped lines to stderr and optional file
  +-- uses LogLevel from config.hpp
  +-- no dependency on Core

Tests (tests/) exercise each component independently.
```

## Dependency diagram

```text
main.cpp
  |-- cipher_core   (commands)
  |-- cipher_config (configuration)
  |-- cipher_logger (logging, depends on cipher_config for LogLevel)
  |-- cipher_memory_commands (REPL remember/recall/forget, depends on cipher_memory)

test_cipher_core.cpp  --> cipher_core   only
test_config.cpp       --> cipher_config only
test_logger.cpp       --> cipher_logger (and transitively cipher_config)
test_memory_commands.cpp --> cipher_memory_commands (and transitively cipher_memory)
```

Neither `cipher_config` nor `cipher_logger` depends on `cipher_core`.
`cipher_core` does not depend on Config, Logger, or Memory.
This keeps each component testable and replaceable in isolation.

## Current v0.4 assistant and integration boundary

`cipher_assistant` is a standalone C++17 library. It provides the replaceable
`IAssistantBackend` interface, central request validation, permission-policy
types, prompt-budget checks, and event envelopes. It is not a runtime dependency
of `cipher_core` or `cipher_memory`.

The Python adapters under `integrations/` are separately tested integration
boundaries, not an enabled application execution path:

```text
Assistant request
       |
       v
cipher_assistant validation and policy types
       |
       +-- OpenClaw adapter: disabled by default; strict probe schema; runtime policy enforcement unverified
       +-- Dodaios adapter: disabled by default; requires explicit isolation gate
       +-- Leon adapter: disabled by default; requires explicit isolation gate
       +-- OVOS adapter: live skill dispatch disabled; offline MockBusClient only in tests
```

All adapters default to fail-closed. `verified_local` is an operator assertion
that the configured endpoint satisfies the loopback hostname contract; it is not
independent evidence of an air gap, no-cloud route, or downstream behavior.
Configured policy is likewise distinct from runtime-enforced policy. Where a
compatible external runtime is unavailable, the adapters report the route or
enforcement as unverified rather than allowing execution.

The shared Python contract validates loopback URLs, rejects redirects, and
performs bounded stream reads. OpenClaw subprocess collection terminates the
direct child on timeout or output overflow; process-tree cleanup beyond that
direct child has not been established as a cross-platform guarantee.

## Local model backends (v0.6)

`ask` talks to exactly one `IAssistantBackend`, chosen in `cipher.conf`:

```text
owner-typed ask  (+ ask --memory <id>, after memory_deny check)
       |
       v
AssistantManager::submit   -- validation, prompt budget, local_only => VerifiedLocal only
       |
       +-- OllamaBackend    (cipher_ollama)  ollama_port      -> 127.0.0.1 HTTP server
       +-- LlamaCppBackend  (cipher_llama)   llama_model_path -> GGUF file, in this process
```

- `LlamaCppBackend` (`include/cipher/llama_backend.hpp`) is built only with
  `-DCIPHER_WITH_LLAMA=ON`, which fetches the pinned llama.cpp release (see
  THIRD_PARTY_NOTICES.md §6). The default build has no llama.cpp code.
- llama.cpp provides inference only. It sees just the prompt CIPHER passes it;
  it has no access to memory, tools, permissions or config. Its answers are
  returned as text. Since v1.0.0, `ModelToolLoop` (CIPHER-side) parses those
  texts for `TOOL_CALL:` lines through the same protocol as Ollama. The backend
  itself never calls a tool. (Before v1.0.0, in v0.6, model tool calls were
  Ollama-only.)
- The model loads once at startup. A missing or invalid model stops startup
  with a clear error; there is no fallback to another backend. Setting both
  `ollama_port` and `llama_model_path` is a configuration error.
- Generation settings come from `cipher.conf` (`llama_context_tokens`,
  `llama_max_output_tokens`, `llama_temperature`; defaults 4096 / 512 / 0.8),
  parsed into `Config::llama` and passed unchanged to `LlamaCppBackend`.
- Each request starts from an empty KV cache, so one `ask` cannot see another.
- The route is `VerifiedLocal` only once the model has loaded; llama.cpp's
  HTTP, OpenSSL and RPC options are switched off in the build.
- Requests honor `timeout_seconds` through llama.cpp's abort callback (CPU).

## Boundaries to preserve as CIPHER grows

```text
Interfaces (terminal / web / voice)
              |
              v
        CIPHER Core API
              |
       +------+------+
       |             |
    Planner      Permission Gate
       |             |
       +------ Tool Registry ------+
              |                    |
        Local tools          Optional adapters
              |
      Storage / Memory
              |
   Replaceable AI Runtime
              |
      Local model files
```

This is a target direction, not an implemented diagram. Components should communicate through small documented interfaces rather than tightly depending on each other's internals.

## Architectural rules

- Keep UI code out of the core.
- Keep model inference behind a replaceable interface.
- Do not make external AI services mandatory for startup or basic operation.
- Keep file, shell, browser, and network tools disabled until permissions and logging exist.
- Add tests with each meaningful capability.
- Store user data in documented, exportable formats.
- Separate the mechanism that approves updates from the code being updated.
- Config and Logger are cross-cutting services, but they must not create circular dependencies.

## v0.2 component details

### ConfigParser

Stateless helper.  Reads a `key = value` text file line by line.
Supported keys: `log_level`, `log_file`.
Unknown keys are rejected (not silently ignored) to surface typos.
Invalid values produce a clear error with a line number.
Returns `ConfigResult` — either a valid `Config` or a list of `ConfigError` items.
A missing file returns default values and no errors (the file is optional).
File location: `cipher.conf` is resolved strictly relative to the process's
current working directory (the directory where CIPHER was launched). It does not
search parent directories, system configuration paths, or the executable location.

### Logger

Owns an optional `std::ofstream`.  Opens it once in append mode at construction.
Writes every message at or above `minimum_level` to stderr and, if open, to the file.
Uses the same platform-safe `localtime_s` / `localtime_r` pattern as `cipher_core.cpp`.
If the log file cannot be opened, the Logger reports the problem to stderr and
continues with stderr-only output — it does not crash the application.
Not thread-safe (CIPHER is currently single-threaded).

### Versioning

The single source of truth for the application version is declared in `CMakeLists.txt`
via `project(CIPHER VERSION ...)`.  CMake generates `version.hpp` into the build tree
from `include/cipher/version.hpp.in` via `configure_file()`.  `CipherCore::version()`
and diagnostic outputs consume these constants (`CIPHER_VERSION`, `CIPHER_VERSION_MAJOR`,
etc.), guaranteeing that the startup banner, command outputs, and logs remain synchronized.

## Current limitations

The C++ executable remains a single-process command-line program with
configuration, diagnostic logging, and a standalone local persistent-memory
library. It has no model runtime enabled by default. An optional Ollama loopback
backend, or an optional in-process llama.cpp backend (`-DCIPHER_WITH_LLAMA=ON`),
is reachable only through the owner-typed `ask` command when `ollama_port` or
`llama_model_path` is set. It has no authentication system, sandbox, or system-control tools. The provider
adapters do not change that: their live routes remain disabled or fail closed unless
their explicit gates and evidence requirements are met.

Model-facing tools (v1.0.0, opt-in via `model_tool_calls`): `time.now`, `system.info`, `filesystem.read`, `filesystem.list`, and `memory.search`, each under its own policy and exact-`yes` confirmation. The v1 loop is described in `docs/V1_ASSISTANT_LOOP.md`, including its limits.

## Serve mode (`cipher --serve`)

`cipher --serve` (`src/main.cpp`) replaces the REPL with a JSON Lines loop over stdin/stdout for an external voice app (Synora). Contract: `docs/CIPHER_API.md`. Same backend selection as `ask`; no sockets are opened by serve itself.

| Module | Files | Role |
|--------|-------|------|
| serve_mode | `include/cipher/serve_mode.hpp`, `src/serve_mode.cpp` | `run_serve()`: parse line, validate, build prompt, submit via `AssistantManager::submit`, sanitize, write one response per request |
| tutor | `include/cipher/tutor.hpp`, `src/tutor.cpp` | Named profile table (only `tutor`), system prompt, reply sanitizer (`sanitize_tutor_reply`), level check |
| conversation_history | `include/cipher/conversation_history.hpp`, `src/conversation_history.cpp` | In-process per-session turn ring (4 sessions LRU), `build_prompt()` enforces `max_history_turns` and byte ceiling |
| serve_gate | `include/cipher/serve_gate.hpp` (header only) | `ServeGate`: process-wide one-request-in-flight flag, source of `busy` |

Memory is touched only for `tutor_<session>_topic` and `tutor_<session>_level`, through `MemoryCommands`, under the normal `PermissionPolicy`. Utterances and replies are never written to disk. Optional S6 cloud fallback is design-only (`docs/CLOUD_FALLBACK.md`).

Not implemented yet (planned for future milestones):
- Automatic memory retrieval into prompts (memory reaches a model only via owner-typed `ask --memory <id>`, local route only; see DECISIONS §20)
- GPU acceleration and streaming output for the in-process llama.cpp backend (CPU, whole answer at once)
- Audio, speech recognition and speech synthesis in CIPHER (the voice app does these; `--serve` is text only)
- Optional cloud fallback for `--serve` (S6, design-only, off by default, owner approval pending)
- HTTP listener for `--serve` (optional loopback wrapper, needs owner decision)
