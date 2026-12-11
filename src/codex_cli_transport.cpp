#include "cipher/codex_cli_transport.hpp"

#include "cipher/cli_transport_common.hpp"
#include "cipher/orchestration/codex_executor.hpp"

#include <cmath>

namespace cipher {

FrontierTransport make_codex_cli_transport(orchestration::ProcessRunner& runner, const std::string& codex_executable,
                                           const std::string& working_directory) {
    return [&runner, codex_executable, working_directory](int, const std::string&, const std::string& body,
                                                          const std::string&, double timeout_seconds) -> HttpResult {
        const std::string tag = "codex cli";
        cli_transport::CliRequest request;
        if (auto refused = cli_transport::read_request(body, kCodexCliMaxPromptBytes, tag, request)) return *refused;

        const orchestration::CodexResult result = orchestration::run_codex(
            runner, codex_executable, request.model, working_directory,
            std::string(kCodexCliPersona) + "\n\n" + request.prompt, static_cast<int>(std::ceil(timeout_seconds * 1000.0)));
        switch (result.status) {
            case orchestration::CodexStatus::Ok: return cli_transport::reply(result.text);
            case orchestration::CodexStatus::Timeout: return cli_transport::failure(HttpOutcome::TimedOut, tag, "timed out");
            case orchestration::CodexStatus::RunnerError:
                return cli_transport::failure(HttpOutcome::ConnectFailed, tag, "could not launch");
            case orchestration::CodexStatus::Failed: break;
        }
        return cli_transport::failure(HttpOutcome::TransportFailed, tag, "call failed");
    };
}

} // namespace cipher
