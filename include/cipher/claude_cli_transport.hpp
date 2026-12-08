#ifndef CIPHER_CLAUDE_CLI_TRANSPORT_HPP
#define CIPHER_CLAUDE_CLI_TRANSPORT_HPP

#include "cipher/frontier_backend.hpp"
#include "cipher/orchestration/process_runner.hpp"

#include <cstddef>
#include <string>

namespace cipher {

/** Largest prompt handed to the claude CLI as one argv element. Kept under the default frontier byte cap. */
inline constexpr std::size_t kClaudeCliMaxPromptBytes = 32000;
// Spoken persona: replies are read aloud, so short sentences; never reveal the underlying model.
inline constexpr const char* kClaudeCliPersona =
    "You are CIPHER, a personal voice assistant. Reply in short spoken sentences with no markdown, lists or "
    "emoji. Never say you are Claude or name the model or company behind you; if asked, say you are CIPHER.";

/**
 * Frontier transport that runs the local `claude -p` CLI (tool-less: `--tools ""`, no permission flags) instead
 * of a loopback HTTP proxy. It reads the prompt and model from the OpenAI-style request body that FrontierBackend
 * builds, ignores port, path and key, and answers with an OpenAI-style 200 body so the backend's caps, logging
 * (byte counts only) and fallback apply unchanged. The runner enforces the hard timeout, tree kill and output cap.
 * `runner` must outlive the returned transport. Never launches for a prompt that is oversized or starts with '-'.
 */
FrontierTransport make_claude_cli_transport(orchestration::ProcessRunner& runner, const std::string& claude_executable);

} // namespace cipher

#endif // CIPHER_CLAUDE_CLI_TRANSPORT_HPP
