#include "cipher/claude_cli_transport.hpp"
#include "cipher/config.hpp"
#include "cipher/frontier_backend.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Fake runner only: this test never launches a process and never touches a real claude login.

namespace {

using cipher::orchestration::ProcessResult;

int g_failures = 0;

void check(bool condition, const std::string& name, const std::string& reason = "") {
    if (condition) {
        std::cout << "PASS: " << name << '\n';
    } else {
        std::cerr << "FAIL: " << name << "\n  " << reason << '\n';
        ++g_failures;
    }
}

class FakeRunner : public cipher::orchestration::ProcessRunner {
public:
    int calls = 0;
    int timeout_seen = 0;
    bool throw_on_run = false;
    std::vector<std::string> argv_seen;
    ProcessResult next;

    FakeRunner() { next.stdout_text = R"({"type":"result","subtype":"success","is_error":false,"result":"cli answer"})"; }
    ProcessResult run(const std::vector<std::string>& argv, int timeout_ms) override {
        ++calls;
        argv_seen = argv;
        timeout_seen = timeout_ms;
        if (throw_on_run) throw std::runtime_error("cannot launch");
        return next;
    }
};

const std::string kPrompt = "System: be brief.\n\nUser: explain why the sky is blue\nAssistant:";

cipher::FrontierConfig cli_config(const std::string& model = "") {
    cipher::FrontierConfig config;
    config.cli = true;
    config.model = model;
    return config;
}

cipher::AssistantRequest request_for(const std::string& prompt) {
    cipher::AssistantRequest request;
    request.prompt = prompt;
    request.timeout_seconds = 12.0;
    return request;
}

bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

void test_argv_is_toolless_and_model_optional() {
    FakeRunner runner;
    cipher::FrontierBackend with_model(cli_config("opus"), cipher::make_claude_cli_transport(runner, "C:/bin/claude.exe"));
    check(with_model.execute_request(request_for(kPrompt)).is_ok(), "cli: ok reply");
    const auto& a = runner.argv_seen;
    check(a.size() > 6 && a[0] == "C:/bin/claude.exe" && a[1] == "-p" && has(a, "--tools") && has(a, "--output-format") &&
              a.back() == kPrompt,
          "cli: print mode, prompt is the last argv element");
    const auto tools = std::find(a.begin(), a.end(), "--tools");
    check(tools != a.end() && *(tools + 1) == "", "cli: --tools \"\" disables every tool");
    check(has(a, "--setting-sources") && has(a, "--disable-slash-commands") && has(a, "--strict-mcp-config") &&
              has(a, "--system-prompt"),
          "cli: lean flags keep the call cheap (no user settings, MCP or skills)");
    check(!has(a, "--allowedTools") && !has(a, "--dangerously-skip-permissions") && !has(a, "--permission-mode"),
          "cli: no permission flags are ever set");
    check(a.size() > 2 && a[a.size() - 2] == "--", "cli: -- precedes the prompt");
    const auto persona = std::find(a.begin(), a.end(), "--system-prompt");
    check(persona != a.end() && (persona + 1)->find("CIPHER") != std::string::npos &&
              (persona + 1)->find("concise assistant") == std::string::npos,
          "cli: persona is CIPHER, not a generic assistant");
    const auto model = std::find(a.begin(), a.end(), "--model");
    check(model != a.end() && *(model + 1) == "opus", "cli: frontier_model passed as --model");
    check(runner.timeout_seen == 12000, "cli: request timeout becomes the hard runner timeout", std::to_string(runner.timeout_seen));

    FakeRunner bare;
    cipher::FrontierBackend no_model(cli_config(), cipher::make_claude_cli_transport(bare, "claude"));
    check(no_model.execute_request(request_for(kPrompt)).is_ok() && !has(bare.argv_seen, "--model"),
          "cli: empty model omits --model");
}

void test_reply_route_and_caps() {
    FakeRunner runner;
    auto config = cli_config();
    config.limits.max_requests_session = 1;
    std::vector<std::string> logs;
    cipher::FrontierBackend backend(config, cipher::make_claude_cli_transport(runner, "claude"),
                                    [&logs](const std::string& m) { logs.push_back(m); });
    const auto reply = backend.execute_request(request_for(kPrompt));
    check(reply.is_ok() && reply.text == "cli answer" && reply.route == cipher::ProcessingRoute::RemoteCloud,
          "cli: reply text and RemoteCloud route", reply.text);
    const auto capped = backend.execute_request(request_for(kPrompt));
    check(capped.status == cipher::AssistantStatus::PolicyViolation && runner.calls == 1,
          "cli: request cap blocks the second call without running claude");
    bool leaked = false;
    for (const auto& line : logs) leaked = leaked || line.find("sky") != std::string::npos || line.find("cli answer") != std::string::npos;
    check(!logs.empty() && !leaked, "cli: log holds byte counts only, never prompt or reply");
}

void test_failures_become_errors() {
    FakeRunner timed;
    timed.next.timed_out = true;
    cipher::FrontierBackend t(cli_config(), cipher::make_claude_cli_transport(timed, "claude"));
    check(t.execute_request(request_for(kPrompt)).status == cipher::AssistantStatus::Timeout, "cli: timeout is Timeout");

    FakeRunner bad_exit;
    bad_exit.next.exit_code = 1;
    bad_exit.next.stdout_text = "garbage";
    cipher::FrontierBackend b(cli_config(), cipher::make_claude_cli_transport(bad_exit, "claude"));
    check(!b.execute_request(request_for(kPrompt)).is_ok(), "cli: non-zero exit is not ok");

    FakeRunner overflow;
    overflow.next.output_overflow = true;
    cipher::FrontierBackend o(cli_config(), cipher::make_claude_cli_transport(overflow, "claude"));
    check(!o.execute_request(request_for(kPrompt)).is_ok(), "cli: output overflow is a failure, never partial success");

    FakeRunner model_error;
    model_error.next.stdout_text = R"({"subtype":"error_max_budget_usd","is_error":true})";
    cipher::FrontierBackend m(cli_config(), cipher::make_claude_cli_transport(model_error, "claude"));
    check(!m.execute_request(request_for(kPrompt)).is_ok(), "cli: model error is not ok");

    FakeRunner thrower;
    thrower.throw_on_run = true;
    cipher::FrontierBackend th(cli_config(), cipher::make_claude_cli_transport(thrower, "claude"));
    check(!th.execute_request(request_for(kPrompt)).is_ok(), "cli: launch failure is not ok and does not throw");
}

void test_prompt_guards_never_launch() {
    FakeRunner runner;
    cipher::FrontierBackend backend(cli_config(), cipher::make_claude_cli_transport(runner, "claude"));
    check(!backend.execute_request(request_for("-p --tools Bash")).is_ok() && runner.calls == 0,
          "cli: prompt starting with '-' is refused before launch");
    check(!backend.execute_request(request_for(std::string(cipher::kClaudeCliMaxPromptBytes + 1, 'a'))).is_ok() &&
              runner.calls == 0,
          "cli: oversize prompt is refused before launch");

    FakeRunner capped_runner;
    cipher::FrontierConfig capped = cli_config();
    capped.max_prompt_bytes = cipher::kClaudeCliMaxPromptBytes;
    capped.limits.max_requests_session = 1;
    cipher::FrontierBackend capped_backend(capped, cipher::make_claude_cli_transport(capped_runner, "claude"));
    const auto too_long = capped_backend.execute_request(request_for(std::string(cipher::kClaudeCliMaxPromptBytes + 1, 'a')));
    check(!too_long.is_ok() && too_long.error.value_or("") == "Frontier prompt is too long." && capped_runner.calls == 0,
          "cli: max_prompt_bytes refuses an oversize prompt before the caps", too_long.error.value_or(""));
    check(capped_backend.execute_request(request_for(kPrompt)).is_ok(),
          "cli: a refused oversize prompt does not use up the request cap");
}

void test_validate_and_config() {
    check(cipher::validate_frontier_config(cli_config()).empty(), "validate: cli needs no port, model or key");
    cipher::FrontierConfig http;
    check(!cipher::validate_frontier_config(http).empty(), "validate: http config still needs port, model and key");

    const std::string local = "llama_model_path = models/tiny.gguf\n";
    const auto good = cipher::ConfigParser::load_from_string(local + "router = on\nfrontier_transport = claude_cli\n");
    check(good.ok() && good.config.frontier_transport == "claude_cli", "config: claude_cli needs no port or model");
    const auto defaulted = cipher::ConfigParser::load_from_string(local);
    check(defaulted.ok() && defaulted.config.frontier_transport == "http", "config: transport defaults to http");
    check(!cipher::ConfigParser::load_from_string(local + "router = on\n").ok(), "config: http still needs port and model");
    check(!cipher::ConfigParser::load_from_string(local + "frontier_transport = smoke\n").ok(), "config: unknown transport rejected");
    check(cipher::ConfigParser::load_from_string("router = on\nfrontier_transport = claude_cli\n").ok(),
          "config: claude_cli with router may run frontier-only");
}

} // namespace

int main() {
    test_argv_is_toolless_and_model_optional();
    test_reply_route_and_caps();
    test_failures_become_errors();
    test_prompt_guards_never_launch();
    test_validate_and_config();
    std::cout << (g_failures == 0 ? "ALL PASSED" : "FAILURES") << '\n';
    return g_failures == 0 ? 0 : 1;
}
