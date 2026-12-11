#ifndef CIPHER_CODEX_CLI_TRANSPORT_HPP
#define CIPHER_CODEX_CLI_TRANSPORT_HPP

#include "cipher/frontier_backend.hpp"
#include "cipher/orchestration/process_runner.hpp"

#include <cstddef>
#include <string>

namespace cipher {

/** Largest prompt handed to the codex CLI as one argv element. Kept under the default frontier byte cap. */
inline constexpr std::size_t kCodexCliMaxPromptBytes = 32000;
// codex exec has no system-prompt flag, so the persona is put in front of the prompt.
inline constexpr const char* kCodexCliPersona =
    "You are CIPHER, a personal voice assistant. Reply in short spoken sentences with no markdown, lists or "
    "emoji. Never say you are Codex or ChatGPT or name the model or company behind you; if asked, say you are "
    "CIPHER. Answer from your own knowledge; do not run commands or read files.";

/** Text of the last agent message in `codex exec --json` output; empty when the turn failed or none was sent. */
std::string parse_codex_jsonl(const std::string& stdout_text);

/**
 * Path of the native codex executable: `codex.exe` (Windows) or `codex` on PATH, else on Windows the binary
 * inside a global npm install (%APPDATA%\npm), since the npm `codex.cmd` shim cannot be launched without a shell.
 * Empty when not found.
 */
std::string find_codex_executable();

/**
 * Frontier transport that runs `codex exec` (read-only sandbox, shell and other tools disabled, no user config,
 * no session files, neutral working directory) instead of a loopback HTTP proxy. Same contract as
 * make_claude_cli_transport: prompt and model come from the OpenAI-style request body, the reply goes back as an
 * OpenAI-style 200 body, and FrontierBackend's caps, byte-count logging and fallback apply unchanged.
 * `runner` must outlive the returned transport. Never launches for a prompt that is oversized or starts with '-'.
 */
FrontierTransport make_codex_cli_transport(orchestration::ProcessRunner& runner, const std::string& codex_executable,
                                           const std::string& working_directory);

} // namespace cipher

#endif // CIPHER_CODEX_CLI_TRANSPORT_HPP
