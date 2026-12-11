#ifndef CIPHER_CLI_TRANSPORT_COMMON_HPP
#define CIPHER_CLI_TRANSPORT_COMMON_HPP

#include "cipher/loopback_http.hpp"

#include <cstddef>
#include <optional>
#include <string>

// Shared by the claude and codex CLI frontier transports: both read the same OpenAI-style request body and
// answer with the same OpenAI-style reply, so FrontierBackend treats them like the HTTP transport.
namespace cipher::cli_transport {

struct CliRequest {
    std::string prompt;
    std::string model;  // may be empty: the CLI's default model
};

/** `tag` + ": " + fixed text. Never put prompt, reply or CLI output in `detail`. */
HttpResult failure(HttpOutcome outcome, const std::string& tag, const char* detail);

/**
 * Prompt and model from the request body. Returns a failure (never launch) when the body has no prompt, the
 * prompt is empty, longer than `max_prompt_bytes` or starts with '-', or the model has whitespace or starts
 * with '-'. Otherwise fills `out` and returns nullopt.
 */
std::optional<HttpResult> read_request(const std::string& body, std::size_t max_prompt_bytes, const std::string& tag,
                                       CliRequest& out);

/** OpenAI-style 200 reply carrying `text` as the assistant message. */
HttpResult reply(const std::string& text);

} // namespace cipher::cli_transport

#endif // CIPHER_CLI_TRANSPORT_COMMON_HPP
