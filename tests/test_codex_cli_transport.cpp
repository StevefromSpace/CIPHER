#include "cipher/codex_cli_transport.hpp"
#include "cipher/config.hpp"
#include "cipher/frontier_backend.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Fake runner only: this test never launches a process and never touches a real codex login.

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

// Shape taken from the codex non-interactive docs (thread/turn events, item.completed agent_message, usage).
const std::string kGoodJsonl =
    "{\"type\":\"thread.started\",\"thread_id\":\"t1\"}\n"
    "{\"type\":\"turn.started\"}\n"
    "{\"type\":\"item.completed\",\"item\":{\"id\":\"item_0\",\"type\":\"reasoning\",\"text\":\"thinking\"}}\n"
    "{\"type\":\"item.completed\",\"item\":{\"id\":\"item_1\",\"type\":\"agent_message\",\"text\":\"codex answer\"}}\n"
    "{\"type\":\"turn.completed\",\"usage\":{\"input_tokens\":10,\"cached_input_tokens\":0,\"output_tokens\":3}}\n";

class FakeRunner : public cipher::orchestration::ProcessRunner {
public:
    int calls = 0;
    int timeout_seen = 0;
    bool throw_on_run = false;
    std::vector<std::string> argv_seen;
    ProcessResult next;

    FakeRunner() { next.stdout_text = kGoodJsonl; }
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

cipher::FrontierTransport transport(FakeRunner& runner) {
    return cipher::make_codex_cli_transport(runner, "C:/bin/codex.exe", "C:/neutral");
}

bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

std::string after(const std::vector<std::string>& v, const std::string& s) {
    const auto it = std::find(v.begin(), v.end(), s);
    return it != v.end() && it + 1 != v.end() ? *(it + 1) : std::string();
}

void test_argv_is_readonly_and_toolless() {
    FakeRunner runner;
    cipher::FrontierBackend backend(cli_config("gpt-5-mini"), transport(runner));
    check(backend.execute_request(request_for(kPrompt)).is_ok(), "codex: ok reply");
    const auto& a = runner.argv_seen;
    check(a.size() > 6 && a[0] == "C:/bin/codex.exe" && a[1] == "exec" && has(a, "--json"), "codex: exec with --json");
    check(after(a, "--sandbox") == "read-only", "codex: read-only sandbox");
    check(after(a, "-c") == "approval_policy=\"never\"", "codex: never asks for approval (exec cannot answer)");
    check(after(a, "-C") == "C:/neutral", "codex: runs in the neutral directory");
    check(has(a, "--ephemeral") && has(a, "--ignore-user-config") && has(a, "--ignore-rules") &&
              has(a, "--skip-git-repo-check"),
          "codex: no session files, user config or rules");
    bool shell_off = false;
    for (std::size_t i = 0; i + 1 < a.size(); ++i) shell_off = shell_off || (a[i] == "--disable" && a[i + 1] == "shell_tool");
    check(shell_off, "codex: shell tool disabled");
    check(!has(a, "workspace-write") && !has(a, "danger-full-access") && !has(a, "--full-auto") &&
              !has(a, "--dangerously-bypass-approvals-and-sandbox"),
          "codex: never a writable sandbox or bypass flag");
    check(after(a, "--model") == "gpt-5-mini", "codex: frontier_model passed as --model");
    check(a.size() >= 2 && a[a.size() - 2] == "--" && a.back().find("CIPHER") != std::string::npos &&
              a.back().find(kPrompt) != std::string::npos,
          "codex: persona plus prompt is the last argv element, after --");
    check(runner.timeout_seen == 12000, "codex: request timeout becomes the hard runner timeout");

    FakeRunner bare;
    cipher::FrontierBackend no_model(cli_config(), transport(bare));
    check(no_model.execute_request(request_for(kPrompt)).is_ok() && !has(bare.argv_seen, "--model"),
          "codex: empty model omits --model");
}

void test_reply_route_and_caps() {
    FakeRunner runner;
    auto config = cli_config();
    config.limits.max_requests_session = 1;
    std::vector<std::string> logs;
    cipher::FrontierBackend backend(config, transport(runner), [&logs](const std::string& m) { logs.push_back(m); });
    const auto reply = backend.execute_request(request_for(kPrompt));
    check(reply.is_ok() && reply.text == "codex answer" && reply.route == cipher::ProcessingRoute::RemoteCloud,
          "codex: last agent_message is the reply, RemoteCloud route", reply.text);
    const auto capped = backend.execute_request(request_for(kPrompt));
    check(capped.status == cipher::AssistantStatus::PolicyViolation && runner.calls == 1,
          "codex: request cap blocks the second call without running codex");
    bool leaked = false;
    for (const auto& line : logs) leaked = leaked || line.find("sky") != std::string::npos || line.find("codex answer") != std::string::npos;
    check(!logs.empty() && !leaked, "codex: log holds byte counts only, never prompt or reply");
}

void test_parse_jsonl() {
    check(cipher::parse_codex_jsonl(kGoodJsonl) == "codex answer", "parse: agent message text");
    check(cipher::parse_codex_jsonl(kGoodJsonl + "{\"type\":\"turn.failed\",\"error\":{\"message\":\"x\"}}\n").empty(),
          "parse: turn.failed means no answer");
    check(cipher::parse_codex_jsonl("{\"type\":\"error\",\"message\":\"Not logged in\"}\n").empty(), "parse: error event");
    check(cipher::parse_codex_jsonl("not json\n{\"type\":\"turn.completed\"}\n").empty(), "parse: no agent message");
    check(cipher::parse_codex_jsonl("\r\n{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"a\"}}\r\n") == "a",
          "parse: tolerates CRLF and blank lines");
}

void test_failures_become_errors() {
    FakeRunner timed;
    timed.next.timed_out = true;
    cipher::FrontierBackend t(cli_config(), transport(timed));
    check(t.execute_request(request_for(kPrompt)).status == cipher::AssistantStatus::Timeout, "codex: timeout is Timeout");

    FakeRunner bad_exit;
    bad_exit.next.exit_code = 1;
    cipher::FrontierBackend b(cli_config(), transport(bad_exit));
    check(!b.execute_request(request_for(kPrompt)).is_ok(), "codex: non-zero exit is not ok, even with a message");

    FakeRunner overflow;
    overflow.next.output_overflow = true;
    cipher::FrontierBackend o(cli_config(), transport(overflow));
    check(!o.execute_request(request_for(kPrompt)).is_ok(), "codex: output overflow is a failure");

    FakeRunner empty;
    empty.next.stdout_text = "{\"type\":\"turn.completed\"}\n";
    cipher::FrontierBackend e(cli_config(), transport(empty));
    check(!e.execute_request(request_for(kPrompt)).is_ok(), "codex: no agent message is not ok");

    FakeRunner thrower;
    thrower.throw_on_run = true;
    cipher::FrontierBackend th(cli_config(), transport(thrower));
    check(!th.execute_request(request_for(kPrompt)).is_ok(), "codex: launch failure is not ok and does not throw");
}

void test_prompt_guards_never_launch() {
    FakeRunner runner;
    cipher::FrontierBackend backend(cli_config(), transport(runner));
    check(!backend.execute_request(request_for("-c sandbox=danger-full-access")).is_ok() && runner.calls == 0,
          "codex: prompt starting with '-' is refused before launch");
    check(!backend.execute_request(request_for(std::string(cipher::kCodexCliMaxPromptBytes + 1, 'a'))).is_ok() &&
              runner.calls == 0,
          "codex: oversize prompt is refused before launch");
    FakeRunner model_runner;
    cipher::FrontierBackend bad_model(cli_config("--full-auto"), transport(model_runner));
    check(!bad_model.execute_request(request_for(kPrompt)).is_ok() && model_runner.calls == 0,
          "codex: model starting with '-' is refused before launch");
}

void test_config() {
    const std::string local = "llama_model_path = models/tiny.gguf\n";
    const auto good = cipher::ConfigParser::load_from_string(local + "router = on\nfrontier_transport = codex_cli\n");
    check(good.ok() && good.config.frontier_transport == "codex_cli", "config: codex_cli needs no port or model");
    check(cipher::ConfigParser::load_from_string("router = on\nfrontier_transport = codex_cli\n").ok(),
          "config: codex_cli with router may run frontier-only");
}

} // namespace

int main() {
    test_argv_is_readonly_and_toolless();
    test_reply_route_and_caps();
    test_parse_jsonl();
    test_failures_become_errors();
    test_prompt_guards_never_launch();
    test_config();
    std::cout << (g_failures == 0 ? "ALL PASSED" : "FAILURES") << '\n';
    return g_failures == 0 ? 0 : 1;
}
