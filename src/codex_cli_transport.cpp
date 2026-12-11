#include "cipher/codex_cli_transport.hpp"

#include "cipher/cli_transport_common.hpp"
#include "cipher/orchestration/executable_resolver.hpp"

#include <nlohmann/json.hpp>

#include <cmath>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <sstream>
#include <system_error>
#include <vector>

namespace cipher {

namespace {

// Tool features codex enables by default; a spoken answer needs none of them.
const char* const kDisabledFeatures[] = {"shell_tool", "unified_exec", "apps", "browser_use", "browser_use_external",
                                         "computer_use", "plugins", "hooks", "image_generation", "multi_agent",
                                         "goals", "view_image", "in_app_browser"};

#ifdef _WIN32
std::string npm_codex_executable() {
    char* appdata = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&appdata, &length, "APPDATA") != 0 || appdata == nullptr) return std::string();
    const std::filesystem::path root(appdata);
    std::free(appdata);
    const std::filesystem::path candidate = root / "npm" / "node_modules" / "@openai" / "codex" / "node_modules" /
                                            "@openai" / "codex-win32-x64" / "vendor" / "x86_64-pc-windows-msvc" /
                                            "bin" / "codex.exe";
    std::error_code ec;
    return std::filesystem::is_regular_file(candidate, ec) && !ec ? candidate.string() : std::string();
}
#endif

} // namespace

std::string parse_codex_jsonl(const std::string& stdout_text) {
    std::istringstream lines(stdout_text);
    std::string line;
    std::string text;
    while (std::getline(lines, line)) {
        const nlohmann::json event = nlohmann::json::parse(line, nullptr, false);
        if (!event.is_object() || !event.contains("type") || !event["type"].is_string()) continue;
        const std::string type = event["type"].get<std::string>();
        if (type == "turn.failed" || type == "error") return std::string();
        if (type != "item.completed" || !event.contains("item") || !event["item"].is_object()) continue;
        const nlohmann::json& item = event["item"];
        if (item.value("type", "") == "agent_message" && item.contains("text") && item["text"].is_string()) {
            text = item["text"].get<std::string>();
        }
    }
    return text;
}

std::string find_codex_executable() {
    const std::string on_path = orchestration::find_executable_on_path("codex");
    if (!on_path.empty()) return on_path;
#ifdef _WIN32
    return npm_codex_executable();
#else
    return std::string();
#endif
}

FrontierTransport make_codex_cli_transport(orchestration::ProcessRunner& runner, const std::string& codex_executable,
                                           const std::string& working_directory) {
    return [&runner, codex_executable, working_directory](int, const std::string&, const std::string& body,
                                                          const std::string&, double timeout_seconds) -> HttpResult {
        const std::string tag = "codex cli";
        cli_transport::CliRequest request;
        if (auto refused = cli_transport::read_request(body, kCodexCliMaxPromptBytes, tag, request)) return *refused;

        // No user config, rules or session files: keeps the call small and leaves no transcript on disk.
        std::vector<std::string> argv{codex_executable, "exec", "--json", "--color", "never", "--skip-git-repo-check",
                                      "--ephemeral", "--ignore-user-config", "--ignore-rules",
                                      "--sandbox", "read-only", "-C", working_directory};
        for (const char* feature : kDisabledFeatures) {
            argv.push_back("--disable");
            argv.push_back(feature);
        }
        if (!request.model.empty()) {
            argv.push_back("--model");
            argv.push_back(request.model);
        }
        argv.push_back("--");
        argv.push_back(std::string(kCodexCliPersona) + "\n\n" + request.prompt);

        orchestration::ProcessResult process;
        try {
            process = runner.run(argv, static_cast<int>(std::ceil(timeout_seconds * 1000.0)));
        } catch (const std::exception&) {
            return cli_transport::failure(HttpOutcome::ConnectFailed, tag, "could not launch");
        }
        if (process.timed_out) return cli_transport::failure(HttpOutcome::TimedOut, tag, "timed out");
        if (process.output_overflow || process.exit_code != 0) {
            return cli_transport::failure(HttpOutcome::TransportFailed, tag, "call failed");
        }
        const std::string text = parse_codex_jsonl(process.stdout_text);
        if (text.empty()) return cli_transport::failure(HttpOutcome::TransportFailed, tag, "call failed");
        return cli_transport::reply(text);
    };
}

} // namespace cipher
