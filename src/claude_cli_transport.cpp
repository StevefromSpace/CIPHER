#include "cipher/claude_cli_transport.hpp"

#include "cipher/orchestration/claude_executor.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <exception>
#include <vector>

namespace cipher {

namespace {

HttpResult failed(HttpOutcome outcome, const char* detail) {
    HttpResult r;
    r.outcome = outcome;
    r.detail = detail;  // fixed text only: never prompt, reply or CLI output
    return r;
}

} // namespace

FrontierTransport make_claude_cli_transport(orchestration::ProcessRunner& runner, const std::string& claude_executable) {
    return [&runner, claude_executable](int, const std::string&, const std::string& body, const std::string&,
                                        double timeout_seconds) -> HttpResult {
        const nlohmann::json request = nlohmann::json::parse(body, nullptr, false);
        if (!request.is_object() || !request.contains("messages") || !request["messages"].is_array() ||
            request["messages"].empty() || !request["messages"][0].is_object() ||
            !request["messages"][0].contains("content") || !request["messages"][0]["content"].is_string()) {
            return failed(HttpOutcome::MalformedResponse, "claude cli: request has no prompt");
        }
        const std::string prompt = request["messages"][0]["content"].get<std::string>();
        const std::string model =
            request.contains("model") && request["model"].is_string() ? request["model"].get<std::string>() : "";
        if (prompt.empty() || prompt.size() > kClaudeCliMaxPromptBytes || prompt[0] == '-') {
            return failed(HttpOutcome::TransportFailed, "claude cli: prompt refused");
        }
        if (model.find_first_of(" \t\r\n") != std::string::npos || (!model.empty() && model[0] == '-')) {
            return failed(HttpOutcome::TransportFailed, "claude cli: model refused");
        }

        // Lean flags: a bare call otherwise loads ~86K tokens of user settings/MCP/skills (measured $0.69 vs $0.0015).
        std::vector<std::string> argv{claude_executable, "-p", "--tools", "", "--no-session-persistence",
                                      "--setting-sources", "", "--disable-slash-commands", "--strict-mcp-config",
                                      "--system-prompt", "You are CIPHER, a personal voice assistant. Answer in short spoken sentences. Never say you are Claude or name the underlying model.",
                                      "--output-format", "json"};
        if (!model.empty()) {
            argv.push_back("--model");
            argv.push_back(model);
        }
        argv.push_back(prompt);

        orchestration::ProcessResult process;
        try {
            process = runner.run(argv, static_cast<int>(std::ceil(timeout_seconds * 1000.0)));
        } catch (const std::exception&) {
            return failed(HttpOutcome::ConnectFailed, "claude cli: could not launch");
        }
        const orchestration::ClaudeResult parsed = orchestration::parse_claude_output(process);
        if (parsed.status == orchestration::ClaudeStatus::Timeout) return failed(HttpOutcome::TimedOut, "claude cli: timed out");
        if (parsed.status != orchestration::ClaudeStatus::Ok) return failed(HttpOutcome::TransportFailed, "claude cli: call failed");

        const nlohmann::json message{{"role", "assistant"}, {"content", parsed.text}};
        const nlohmann::json reply{{"choices", nlohmann::json::array({nlohmann::json{{"message", message}}})}};
        HttpResult ok;
        ok.outcome = HttpOutcome::Ok;
        ok.status_code = 200;
        ok.body = reply.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
        return ok;
    };
}

} // namespace cipher
