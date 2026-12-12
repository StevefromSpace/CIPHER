#include "cipher/claude_cli_transport.hpp"

#include "cipher/cli_transport_common.hpp"
#include "cipher/orchestration/claude_executor.hpp"

#include <cmath>
#include <exception>
#include <vector>

namespace cipher {

FrontierTransport make_claude_cli_transport(orchestration::ProcessRunner& runner, const std::string& claude_executable) {
    return [&runner, claude_executable](int, const std::string&, const std::string& body, const std::string&,
                                        double timeout_seconds) -> HttpResult {
        const std::string tag = "claude cli";
        cli_transport::CliRequest request;
        if (auto refused = cli_transport::read_request(body, kClaudeCliMaxPromptBytes, tag, request)) return *refused;

        // Lean flags: a bare call otherwise loads ~86K tokens of user settings/MCP/skills (measured $0.69 vs $0.0015).
        std::vector<std::string> argv{claude_executable, "-p", "--tools", "", "--no-session-persistence",
                                      "--setting-sources", "", "--disable-slash-commands", "--strict-mcp-config",
                                      "--system-prompt", kClaudeCliPersona,
                                      "--output-format", "json"};
        if (!request.model.empty()) {
            argv.push_back("--model");
            argv.push_back(request.model);
        }
        argv.push_back("--");  // the prompt can never be parsed as a flag
        argv.push_back(request.prompt);

        orchestration::ProcessResult process;
        try {
            process = runner.run(argv, static_cast<int>(std::ceil(timeout_seconds * 1000.0)));
        } catch (const std::exception&) {
            return cli_transport::failure(HttpOutcome::ConnectFailed, tag, "could not launch");
        }
        const orchestration::ClaudeResult parsed = orchestration::parse_claude_output(process);
        if (parsed.status == orchestration::ClaudeStatus::Timeout) {
            return cli_transport::failure(HttpOutcome::TimedOut, tag, "timed out");
        }
        if (parsed.status != orchestration::ClaudeStatus::Ok) {
            return cli_transport::failure(HttpOutcome::TransportFailed, tag, "call failed");
        }
        return cli_transport::reply(parsed.text);
    };
}

} // namespace cipher
