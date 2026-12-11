#pragma once

#include "cipher/orchestration/process_runner.hpp"

#include <string>
#include <vector>

namespace cipher::orchestration {

// Protocol from the codex non-interactive docs (codex-cli 0.177.1): `codex exec --json` prints JSONL events;
// the answer is the last {"type":"item.completed","item":{"type":"agent_message","text":...}}; a failed turn
// prints {"type":"turn.failed"} or {"type":"error"}. Not yet observed live (needs `codex login`).
enum class CodexStatus {
    Ok,
    Timeout,
    Failed,       // non-zero exit, output overflow, failed turn or no agent message
    RunnerError,  // the runner itself threw (could not launch)
};

const char* to_string(CodexStatus status);

struct CodexResult {
    CodexStatus status = CodexStatus::Failed;
    std::string text;  // only set when status is Ok
};

// Fixed argv: read-only sandbox, shell and other tools disabled, no user config, rules or session files, run in
// `working_directory`. The prompt is one argv element after "--". Throws std::invalid_argument for an empty prompt,
// a prompt or model starting with '-', or a model containing whitespace. Empty model = the CLI default.
std::vector<std::string> build_codex_argv(const std::string& executable, const std::string& model,
                                          const std::string& working_directory, const std::string& prompt);

// Text of the last agent message; empty when the turn failed or none was sent. Never throws.
std::string parse_codex_jsonl(const std::string& stdout_text);

// Native codex executable on PATH, else on Windows the binary inside a global npm install (%APPDATA%\npm), since
// the npm `codex.cmd` shim cannot be launched without a shell. Empty when not found.
std::string find_codex_executable();

// One bounded codex call through the runner (argv as build_codex_argv), classified.
CodexResult run_codex(ProcessRunner& runner, const std::string& executable, const std::string& model,
                      const std::string& working_directory, const std::string& prompt, int timeout_ms);

}  // namespace cipher::orchestration
