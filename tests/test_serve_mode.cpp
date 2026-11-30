#include "cipher/serve_mode.hpp"

#include <nlohmann/json.hpp>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_passes = 0;

void check(bool condition, const std::string& name, const std::string& reason) {
    if (condition) {
        std::cout << "PASS: " << name << '\n';
        ++g_passes;
    } else {
        std::cerr << "FAIL: " << name << "\n  " << reason << '\n';
        ++g_failures;
    }
}

class ScriptedBackend : public cipher::IAssistantBackend {
public:
    cipher::AssistantResponse reply;
    int dispatches = 0;
    cipher::AssistantRequest last_request;

    std::string backend_id() const override { return "scripted_backend"; }
    bool is_available() override { return true; }
    cipher::AssistantCapabilities capabilities() const override {
        cipher::AssistantCapabilities caps;
        caps.processing_route = cipher::ProcessingRoute::VerifiedLocal;
        return caps;
    }
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest& request) override {
        ++dispatches;
        last_request = request;
        return reply;
    }
};

// Runs the loop and parses stdout; every output line must be a JSON object with id, text, status.
std::vector<nlohmann::json> serve(cipher::IAssistantBackend* backend, const std::string& input, bool* clean = nullptr,
                                  const cipher::ServeOptions& options = cipher::ServeOptions{}) {
    std::istringstream in(input);
    std::ostringstream out;
    const int rc = cipher::run_serve(backend, in, out, 30.0, options);
    std::vector<nlohmann::json> replies;
    std::istringstream lines(out.str());
    std::string line;
    bool all_valid = rc == 0;
    while (std::getline(lines, line)) {
        const nlohmann::json j = nlohmann::json::parse(line, nullptr, false);
        all_valid = all_valid && j.is_object() && j.contains("id") && j.contains("text") && j.contains("status") &&
                    !j["text"].get<std::string>().empty();
        replies.push_back(j);
    }
    if (clean) *clean = all_valid;
    return replies;
}

void test_ok_reply_echoes_id() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "Four.";
    bool clean = false;
    const auto r = serve(&backend, "{\"id\":\"7\",\"session\":\"s\",\"text\":\"what is 2+2?\"}\n", &clean);
    check(clean && r.size() == 1 && r[0]["id"] == "7" && r[0]["status"] == "ok" && r[0]["text"] == "Four.",
          "ok: reply carries id, text, status", r.empty() ? "no output" : r[0].dump());
    check(backend.last_request.prompt.find("User: what is 2+2?") != std::string::npos && backend.last_request.local_only &&
              !backend.last_request.request_tools,
          "ok: plain local request without tools", "request flags changed");
}

void test_bad_requests_never_dispatch_or_crash() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "x";
    bool clean = false;
    const auto r = serve(&backend,
                         "not json\n[1]\n{\"id\":\"1\"}\n{\"id\":1,\"text\":\"hi\"}\n{\"id\":\"2\",\"text\":\"   \"}\n",
                         &clean);
    bool all_bad = r.size() == 5;
    for (const auto& j : r) all_bad = all_bad && j["status"] == "bad_request";
    check(clean && all_bad && backend.dispatches == 0, "bad_request: malformed lines answered, backend untouched",
          "replies: " + std::to_string(r.size()) + ", dispatches: " + std::to_string(backend.dispatches));
    check(r.size() == 5 && r[2]["id"] == "1" && r[4]["id"] == "2", "bad_request: id is echoed when present",
          "ids not echoed");
}

void test_blank_lines_are_skipped_and_loop_continues() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "yes";
    const auto r = serve(&backend, "\n  \nnot json\n\xEF\xBB\xBF{\"id\":\"a\",\"text\":\"hi\"}\n{\"id\":\"b\",\"text\":\"hi\"}");
    check(r.size() == 3 && r[1]["status"] == "ok" && r[2]["id"] == "b",
          "loop: blanks skipped, BOM tolerated, last line without newline answered", "replies: " + std::to_string(r.size()));
}

void test_too_long_never_dispatches() {
    ScriptedBackend backend;
    const std::string big(cipher::ContextBudget{}.max_prompt_bytes + 1, 'a');
    bool clean = false;
    const auto r = serve(&backend, "{\"id\":\"9\",\"text\":\"" + big + "\"}\n", &clean);
    check(clean && r.size() == 1 && r[0]["status"] == "too_long" && backend.dispatches == 0,
          "too_long: oversized text refused before dispatch", r.empty() ? "no output" : r[0]["status"].dump());
}

void test_backend_failures_report_unavailable() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::ConnectionError;
    backend.reply.text = "raw internal detail";
    bool clean = false;
    auto r = serve(&backend, "{\"id\":\"3\",\"text\":\"hi\"}\n", &clean);
    check(clean && r.size() == 1 && r[0]["status"] == "backend_unavailable" &&
              r[0]["text"].get<std::string>().find("raw internal") == std::string::npos,
          "backend failure: backend_unavailable with speakable text, no internal detail", r.empty() ? "none" : r[0].dump());

    r = serve(nullptr, "{\"id\":\"4\",\"text\":\"hi\"}\n", &clean);
    check(clean && r.size() == 1 && r[0]["status"] == "backend_unavailable" && r[0]["id"] == "4",
          "no backend configured: backend_unavailable", r.empty() ? "none" : r[0].dump());
}

void test_timeout_status_is_reported() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Timeout;
    backend.reply.text = "raw internal detail";
    bool clean = false;
    const auto r = serve(&backend, "{\"id\":\"t\",\"text\":\"hi\"}\n", &clean);
    check(clean && r.size() == 1 && r[0]["status"] == "timeout" && r[0]["id"] == "t" &&
              r[0]["text"].get<std::string>().find("raw internal") == std::string::npos,
          "timeout: backend Timeout maps to timeout with speakable text", r.empty() ? "none" : r[0].dump());
}

void test_timeout_seconds_reach_the_backend() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "ok";
    std::istringstream in("{\"id\":\"1\",\"text\":\"hi\"}\n");
    std::ostringstream out;
    cipher::run_serve(&backend, in, out, 7.0);
    check(backend.last_request.timeout_seconds == 7.0, "timeout: configured seconds are passed to the backend",
          std::to_string(backend.last_request.timeout_seconds));
}

// Re-enters run_serve from inside a backend call, so the gate sees a request already in flight.
class ReentrantBackend : public ScriptedBackend {
public:
    std::string inner_output;
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest& request) override {
        std::istringstream in("{\"id\":\"inner\",\"text\":\"hi\"}\n");
        std::ostringstream out;
        cipher::run_serve(this, in, out);
        inner_output = out.str();
        return ScriptedBackend::execute_request(request);
    }
};

void test_busy_when_request_in_flight() {
    ReentrantBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "done";
    bool clean = false;
    const auto r = serve(&backend, "{\"id\":\"outer\",\"text\":\"hi\"}\n", &clean);
    const auto inner = nlohmann::json::parse(backend.inner_output, nullptr, false);
    check(clean && r.size() == 1 && r[0]["status"] == "ok" && inner.is_object() && inner["status"] == "busy" &&
              inner["id"] == "inner" && backend.dispatches == 1,
          "busy: overlapping request answered busy without dispatch", backend.inner_output);
    const auto after = serve(&backend, "{\"id\":\"b\",\"text\":\"hi\"}\n", &clean);
    check(clean && after.size() == 1 && after[0]["status"] == "ok", "busy: gate released after the request", "gate stuck");
}

void test_utf8_and_escapes_round_trip() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "caf\xC3\xA9 \"quoted\"\nline2";
    const auto r = serve(&backend, "{\"id\":\"u\",\"text\":\"\xC3\xA9\"}\n");
    check(r.size() == 1 && r[0]["text"] == "caf\xC3\xA9 \"quoted\" line2" &&
              backend.last_request.prompt.find("User: \xC3\xA9\n") != std::string::npos,
          "utf-8 and newlines: stay on one protocol line", r.empty() ? "none" : r[0].dump());
}

} // namespace

int main() {
    test_ok_reply_echoes_id();
    test_bad_requests_never_dispatch_or_crash();
    test_blank_lines_are_skipped_and_loop_continues();
    test_too_long_never_dispatches();
    test_backend_failures_report_unavailable();
    test_timeout_status_is_reported();
    test_timeout_seconds_reach_the_backend();
    test_busy_when_request_in_flight();
    test_utf8_and_escapes_round_trip();
    std::cout << "\n" << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
