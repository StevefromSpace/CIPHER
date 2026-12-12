#include "cipher/orchestration/codex_executor.hpp"

#include "cipher/orchestration/executable_resolver.hpp"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace cipher::orchestration {

namespace {

// Tool features codex enables by default; CIPHER's callers need none of them.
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

}  // namespace

const char* to_string(CodexStatus status) {
    switch (status) {
        case CodexStatus::Ok: return "ok";
        case CodexStatus::Timeout: return "timeout";
        case CodexStatus::Failed: return "failed";
        case CodexStatus::RunnerError: return "runner_error";
    }
    return "failed";
}

std::vector<std::string> build_codex_argv(const std::string& executable, const std::string& model,
                                          const std::string& working_directory, const std::string& prompt) {
    if (prompt.empty() || prompt[0] == '-') throw std::invalid_argument("codex prompt refused");
    if (model.find_first_of(" \t\r\n") != std::string::npos || (!model.empty() && model[0] == '-')) {
        throw std::invalid_argument("codex model refused");
    }
    std::vector<std::string> argv{executable, "exec", "--json", "--color", "never", "--skip-git-repo-check",
                                  "--ephemeral", "--ignore-user-config", "--ignore-rules",
                                  "--sandbox", "read-only", "-c", "approval_policy=\"never\"",
                                  "-C", working_directory};
    for (const char* feature : kDisabledFeatures) {
        argv.push_back("--disable");
        argv.push_back(feature);
    }
    if (!model.empty()) {
        argv.push_back("--model");
        argv.push_back(model);
    }
    argv.push_back("--");
    argv.push_back(prompt);
    return argv;
}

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
    const std::string on_path = find_executable_on_path("codex");
    if (!on_path.empty()) return on_path;
#ifdef _WIN32
    return npm_codex_executable();
#else
    return std::string();
#endif
}

CodexResult run_codex(ProcessRunner& runner, const std::string& executable, const std::string& model,
                      const std::string& working_directory, const std::string& prompt, int timeout_ms) {
    const std::vector<std::string> argv = build_codex_argv(executable, model, working_directory, prompt);
    ProcessResult process;
    try {
        process = runner.run(argv, timeout_ms);
    } catch (const std::exception&) {
        return {CodexStatus::RunnerError, std::string()};
    }
    if (process.timed_out) return {CodexStatus::Timeout, std::string()};
    if (process.output_overflow || process.exit_code != 0) return {CodexStatus::Failed, std::string()};
    std::string text = parse_codex_jsonl(process.stdout_text);
    if (text.empty()) return {CodexStatus::Failed, std::string()};
    return {CodexStatus::Ok, std::move(text)};
}

}  // namespace cipher::orchestration
