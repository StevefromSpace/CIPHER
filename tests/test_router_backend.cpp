#include "cipher/config.hpp"
#include "cipher/frontier_backend.hpp"
#include "cipher/router_backend.hpp"
#include "cipher/serve_mode.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// Fake transport and scripted backends only: this test never opens a socket and never reads a real key.

namespace {

int g_failures = 0;
int g_passes = 0;

void check(bool condition, const std::string& name, const std::string& reason = "") {
    if (condition) {
        std::cout << "PASS: " << name << '\n';
        ++g_passes;
    } else {
        std::cerr << "FAIL: " << name << "\n  " << reason << '\n';
        ++g_failures;
    }
}

const std::string kSentinelKey = "sk-test-SENTINEL-1234567890";

class ScriptedLocal : public cipher::IAssistantBackend {
public:
    int calls = 0;
    std::string backend_id() const override { return "scripted_local"; }
    bool is_available() override { return true; }
    cipher::AssistantCapabilities capabilities() const override {
        cipher::AssistantCapabilities caps;
        caps.processing_route = cipher::ProcessingRoute::VerifiedLocal;
        return caps;
    }
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest&) override {
        ++calls;
        cipher::AssistantResponse resp;
        resp.status = cipher::AssistantStatus::Ok;
        resp.text = "local answer";
        resp.route = cipher::ProcessingRoute::VerifiedLocal;
        return resp;
    }
};

struct FakeFrontier {
    int calls = 0;
    int port_seen = 0;
    std::string path_seen, body_seen, key_seen;
    cipher::HttpResult result;

    FakeFrontier() {
        result.outcome = cipher::HttpOutcome::Ok;
        result.status_code = 200;
        result.body = R"({"choices":[{"message":{"role":"assistant","content":"frontier answer"}}]})";
    }
    cipher::FrontierTransport transport() {
        return [this](int port, const std::string& path, const std::string& body, const std::string& key, double) {
            ++calls;
            port_seen = port;
            path_seen = path;
            body_seen = body;
            key_seen = key;
            return result;
        };
    }
};

cipher::FrontierConfig good_config() {
    cipher::FrontierConfig config;
    config.port = 18080;
    config.model = "big-model";
    config.api_key = kSentinelKey;
    return config;
}

cipher::AssistantRequest request_for(const std::string& utterance, bool local_only = false) {
    cipher::AssistantRequest request;
    request.prompt = "System: be brief.\n\nUser: " + utterance + "\nAssistant:";
    request.local_only = local_only;
    return request;
}

const std::string kHard = "Please explain why the sky is blue, step by step.";

// ---- routing ----

void test_choose_route() {
    check(cipher::choose_route(request_for("hi there").prompt) == cipher::RouteChoice::Local, "route: short simple is local");
    check(cipher::choose_route(request_for(kHard).prompt) == cipher::RouteChoice::Frontier, "route: hard cue is frontier");
    check(cipher::choose_route(request_for("please run the tool").prompt) == cipher::RouteChoice::Frontier,
          "route: tool-heavy is frontier");
    check(cipher::choose_route(request_for(std::string(500, 'a')).prompt) == cipher::RouteChoice::Frontier,
          "route: long is frontier");
    // The system prompt wording must not trigger a route: only the newest utterance counts.
    const std::string prompt = "System: please analyze and compare in detail.\n\nUser: hi\nAssistant:";
    check(cipher::choose_route(prompt) == cipher::RouteChoice::Local, "route: system prompt cues are ignored");
    check(cipher::latest_utterance(prompt) == "hi", "route: latest_utterance strips markers");
}

void test_router_sends_hard_prompt_to_frontier() {
    ScriptedLocal local;
    FakeFrontier fake;
    cipher::FrontierBackend frontier(good_config(), fake.transport());
    cipher::RouterBackend router(&local, &frontier, true);
    const auto reply = router.execute_request(request_for(kHard));
    check(reply.is_ok() && reply.text == "frontier answer", "router: hard prompt answered by frontier", reply.text);
    check(reply.route == cipher::ProcessingRoute::RemoteCloud, "router: frontier reply is RemoteCloud");
    check(local.calls == 0 && fake.calls == 1, "router: hard prompt does not call local");
    check(fake.port_seen == 18080 && fake.path_seen == "/v1/chat/completions", "frontier: loopback port and OpenAI path");
    const auto sent = nlohmann::json::parse(fake.body_seen, nullptr, false);
    check(sent.is_object() && sent["model"] == "big-model" && sent["stream"] == false &&
              sent["messages"].size() == 1 && sent["messages"][0]["role"] == "user" &&
              sent["messages"][0]["content"] == request_for(kHard).prompt,
          "frontier: OpenAI chat body carries only the prompt", fake.body_seen);
}

void test_router_keeps_simple_and_local_only_local() {
    ScriptedLocal local;
    FakeFrontier fake;
    cipher::FrontierBackend frontier(good_config(), fake.transport());
    cipher::RouterBackend router(&local, &frontier, true);
    check(router.execute_request(request_for("hello")).text == "local answer", "router: simple prompt stays local");
    check(router.execute_request(request_for(kHard, true)).text == "local answer", "router: local_only never goes remote");
    check(fake.calls == 0 && local.calls == 2, "router: frontier untouched for simple and local_only");
}

class DownLocal : public ScriptedLocal {
public:
    bool is_available() override { return false; }
};

// CIPHER on weak hardware: no local model running, the frontier still answers (simple prompts too).
void test_frontier_answers_when_local_is_down() {
    DownLocal local;
    FakeFrontier fake;
    cipher::FrontierBackend frontier(good_config(), fake.transport());
    cipher::RouterBackend router(&local, &frontier, true);
    check(router.is_available(), "router: available when only the frontier is");
    const auto reply = router.execute_request(request_for("hello"));
    check(reply.is_ok() && reply.text == "frontier answer" && local.calls == 0, "router: simple prompt goes to frontier when local is down", reply.text);
    const auto local_only = router.execute_request(request_for("hello", true));
    check(!local_only.is_ok() || local_only.text != "frontier answer", "router: local_only never goes remote even when local is down");
    cipher::RouterBackend off(&local, &frontier, false);
    check(!off.is_available(), "router: unavailable when local is down and router is off");
}

// No local model configured at all (frontier-only CIPHER): the frontier answers, local_only is refused.
void test_frontier_only_without_local_backend() {
    FakeFrontier fake;
    cipher::FrontierBackend frontier(good_config(), fake.transport());
    cipher::RouterBackend router(nullptr, &frontier, true);
    check(router.execute_request(request_for("hello")).text == "frontier answer", "router: frontier-only answers");
    check(!router.execute_request(request_for("hello", true)).is_ok() && fake.calls == 1, "router: frontier-only refuses local_only");
}

void test_router_off_never_calls_frontier() {
    ScriptedLocal local;
    FakeFrontier fake;
    cipher::FrontierBackend frontier(good_config(), fake.transport());
    cipher::RouterBackend router(&local, &frontier, false);
    check(router.execute_request(request_for(kHard)).text == "local answer" && fake.calls == 0,
          "router off: hard prompt stays local, frontier never called");
}

void test_router_capability_blocks_local_only_submit() {
    ScriptedLocal local;
    cipher::RouterBackend router(&local, nullptr, true);
    cipher::AssistantRequest request = request_for("hi", true);
    check(cipher::AssistantManager::submit(&router, request).status == cipher::AssistantStatus::PolicyViolation,
          "router: local_only submit is rejected (route is Mixed)");
}

// ---- fallback ----

void test_fallback_to_local() {
    struct Case { const char* name; cipher::HttpOutcome outcome; int status; const char* body; };
    const std::vector<Case> cases = {
        {"unreachable", cipher::HttpOutcome::ConnectFailed, 0, ""},
        {"timeout", cipher::HttpOutcome::TimedOut, 0, ""},
        {"auth error", cipher::HttpOutcome::Ok, 401, "{}"},
        {"http 500", cipher::HttpOutcome::Ok, 500, "oops"},
        {"malformed body", cipher::HttpOutcome::Ok, 200, "not json"},
        {"empty content", cipher::HttpOutcome::Ok, 200, R"({"choices":[{"message":{"content":""}}]})"},
    };
    for (const Case& c : cases) {
        ScriptedLocal local;
        FakeFrontier fake;
        fake.result.outcome = c.outcome;
        fake.result.status_code = c.status;
        fake.result.body = c.body;
        cipher::FrontierBackend frontier(good_config(), fake.transport());
        cipher::RouterBackend router(&local, &frontier, true);
        const auto reply = router.execute_request(request_for(kHard));
        check(reply.text == "local answer" && local.calls == 1 && fake.calls == 1,
              std::string("fallback: ") + c.name + " falls back to local once, no retry", reply.text);
    }
}

// ---- caps ----

void test_request_cap_session() {
    FakeFrontier fake;
    cipher::FrontierConfig config = good_config();
    config.limits.max_requests_session = 2;
    cipher::FrontierBackend frontier(config, fake.transport());
    const auto request = request_for(kHard);
    check(frontier.execute_request(request).is_ok() && frontier.execute_request(request).is_ok(), "caps: first two requests ok");
    const auto third = frontier.execute_request(request);
    check(third.status == cipher::AssistantStatus::PolicyViolation && fake.calls == 2,
          "caps: session request cap stops the third without a call");
}

void test_request_cap_day_resets_next_day() {
    FakeFrontier fake;
    long long day = 100;
    cipher::FrontierConfig config = good_config();
    config.limits.max_requests_day = 1;
    cipher::FrontierBackend frontier(config, fake.transport(), nullptr, [&day] { return day; });
    const auto request = request_for(kHard);
    check(frontier.execute_request(request).is_ok(), "day cap: first ok");
    check(frontier.execute_request(request).status == cipher::AssistantStatus::PolicyViolation && fake.calls == 1,
          "day cap: second blocked without a call");
    day = 101;
    check(frontier.execute_request(request).is_ok() && fake.calls == 2, "day cap: next day allows again");
}

void test_day_cap_survives_restart() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "cipher_test_frontier_usage";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string file = (dir / "usage.txt").string();
    long long day = 100;
    const auto clock = [&day] { return day; };
    cipher::FrontierConfig config = good_config();
    config.limits.max_requests_day = 2;
    config.usage_file = file;
    const auto request = request_for(kHard);
    FakeFrontier fake;
    {
        cipher::FrontierBackend first_run(config, fake.transport(), nullptr, clock);
        check(first_run.execute_request(request).is_ok(), "usage file: first run request ok");
    }
    cipher::FrontierBackend second_run(config, fake.transport(), nullptr, clock);
    check(second_run.execute_request(request).is_ok(), "usage file: restart allows up to the cap");
    check(second_run.execute_request(request).status == cipher::AssistantStatus::PolicyViolation && fake.calls == 2,
          "usage file: day cap survives a restart");
    day = 101;
    check(second_run.execute_request(request).is_ok() && fake.calls == 3, "usage file: next day resets");

    // The slot is written before the call, so a crash or timeout mid-call still counts.
    std::string seen_during_call;
    cipher::FrontierBackend counting(config, [&](int, const std::string&, const std::string&, const std::string&, double) {
        std::ifstream in(file);
        std::getline(in, seen_during_call);
        return fake.result;
    }, nullptr, clock);
    check(counting.execute_request(request).is_ok() && seen_during_call.rfind("101 2 ", 0) == 0,
          "usage file: request counted before it is sent", seen_during_call);

    { std::ofstream(file, std::ios::trunc) << "not a number\n"; }
    cipher::FrontierBackend corrupt(config, fake.transport(), nullptr, clock);
    check(corrupt.execute_request(request).status == cipher::AssistantStatus::PolicyViolation && fake.calls == 3,
          "usage file: corrupt file fails closed without a call");

    config.usage_file = (dir / "missing_dir" / "usage.txt").string();
    cipher::FrontierBackend unwritable(config, fake.transport(), nullptr, clock);
    check(unwritable.execute_request(request).status == cipher::AssistantStatus::PolicyViolation && fake.calls == 3,
          "usage file: unwritable file fails closed without a call");
    std::filesystem::remove_all(dir);
}

void test_byte_caps() {
    {
        FakeFrontier fake;
        cipher::FrontierConfig config = good_config();
        config.limits.max_bytes_session = 10;
        cipher::FrontierBackend frontier(config, fake.transport());
        check(frontier.execute_request(request_for(kHard)).status == cipher::AssistantStatus::PolicyViolation &&
                  fake.calls == 0,
              "byte cap: oversize request is refused before sending");
    }
    {
        FakeFrontier fake;
        cipher::FrontierConfig config = good_config();
        const std::size_t one = 200 + fake.result.body.size();  // body is ~200 bytes plus the canned reply
        config.limits.max_bytes_day = one + 50;
        cipher::FrontierBackend frontier(config, fake.transport());
        check(frontier.execute_request(request_for(kHard)).is_ok(), "byte cap: first fits");
        check(frontier.execute_request(request_for(kHard)).status == cipher::AssistantStatus::PolicyViolation &&
                  fake.calls == 1,
              "byte cap: received bytes count, second blocked");
    }
}

void test_router_capped_falls_back_local() {
    ScriptedLocal local;
    FakeFrontier fake;
    cipher::FrontierConfig config = good_config();
    config.limits.max_requests_session = 1;
    cipher::FrontierBackend frontier(config, fake.transport());
    cipher::RouterBackend router(&local, &frontier, true);
    router.execute_request(request_for(kHard));
    const auto reply = router.execute_request(request_for(kHard));
    check(reply.text == "local answer" && fake.calls == 1 && local.calls == 1, "router: capped frontier falls back to local");
}

// ---- fail closed ----

void test_invalid_frontier_config_fails_closed() {
    FakeFrontier fake;
    for (const char* bad_key : {"", "has space", "line\r\nbreak"}) {
        cipher::FrontierConfig config = good_config();
        config.api_key = bad_key;
        check(!cipher::validate_frontier_config(config).empty(), std::string("validate: bad key '") + bad_key + "' rejected");
        cipher::FrontierBackend frontier(config, fake.transport());
        check(!frontier.is_available() &&
                  frontier.execute_request(request_for(kHard)).status == cipher::AssistantStatus::Unavailable,
              "backend: bad key is unavailable and never calls");
    }
    cipher::FrontierConfig no_port = good_config();
    no_port.port = 0;
    cipher::FrontierConfig no_model = good_config();
    no_model.model.clear();
    check(!cipher::validate_frontier_config(no_port).empty() && !cipher::validate_frontier_config(no_model).empty(),
          "validate: missing port or model rejected");
    check(cipher::validate_frontier_config(good_config()).empty(), "validate: good config accepted");
    check(fake.calls == 0, "backend: no call for any invalid config");
}

void test_config_keys() {
    check(!cipher::ConfigParser::defaults().router_on, "config: router defaults off");
    check(cipher::ConfigParser::load_from_string("router = off\n").ok(), "config: router=off ok with nothing else");
    const std::string local = "llama_model_path = models/tiny.gguf\n";
    const std::string full = local + "router = on\nfrontier_port = 18080\nfrontier_model = m\n";
    const auto good = cipher::ConfigParser::load_from_string(full + "frontier_key_env = MY_KEY\nfrontier_max_requests_day = 5\n");
    check(good.ok() && good.config.router_on && good.config.frontier_port == 18080 &&
              good.config.frontier_key_env == "MY_KEY" && good.config.frontier_max_requests_day == 5 &&
              good.config.frontier_max_requests_session == 20,
          "config: valid router config parses with defaults");
    check(cipher::ConfigParser::load_from_string(local + "router = on\nfrontier_model = m\n").errors.size() == 1,
          "config: router on without port rejected");
    check(!cipher::ConfigParser::load_from_string(local + "router = on\nfrontier_port = 18080\n").ok(),
          "config: router on without model rejected");
    check(cipher::ConfigParser::load_from_string("router = on\nfrontier_port = 18080\nfrontier_model = m\n").ok(),
          "config: router on without a local backend runs frontier-only");
    check(!cipher::ConfigParser::load_from_string("router = maybe\n").ok(), "config: bad router value rejected");
    check(!cipher::ConfigParser::load_from_string(full + "frontier_port = 70000\n").ok(), "config: bad port rejected");
    check(!cipher::ConfigParser::load_from_string(full + "frontier_key_env = sk-abc.def\n").ok(),
          "config: a key-looking value is not an env var name");
    check(!cipher::ConfigParser::load_from_string(full + "frontier_max_bytes_day = 0\n").ok(), "config: zero cap rejected");
    const auto usage = cipher::ConfigParser::load_from_string(full + "frontier_usage_file = C:/x/usage.txt\n");
    check(usage.ok() && usage.config.frontier_usage_file == "C:/x/usage.txt", "config: frontier_usage_file parses");
    check(cipher::ConfigParser::defaults().frontier_usage_file.empty(), "config: frontier_usage_file defaults off");
}

// ---- secret hygiene and serve ----

void test_secret_hygiene() {
    ScriptedLocal local;
    FakeFrontier fake;
    std::vector<std::string> logs;
    cipher::FrontierBackend frontier(good_config(), fake.transport(),
                                     [&logs](const std::string& m) { logs.push_back(m); });
    const auto request = request_for("Please explain why 'secret-prompt-text' matters, step by step.");
    const auto reply = frontier.execute_request(request);
    check(fake.key_seen == kSentinelKey, "hygiene: key reaches the transport only");
    check(logs.size() == 1 && logs[0].find("sent_bytes=") != std::string::npos &&
              logs[0].find("received_bytes=") != std::string::npos,
          "hygiene: one byte-count log line per request");
    bool leaked = false;
    for (const auto& line : logs) {
        leaked = leaked || line.find(kSentinelKey) != std::string::npos || line.find("secret-prompt-text") != std::string::npos ||
                 line.find("frontier answer") != std::string::npos;
    }
    check(!leaked, "hygiene: logs hold no key, prompt or reply");
    check(reply.error.value_or("").find(kSentinelKey) == std::string::npos, "hygiene: no key in response");

    fake.result.status_code = 500;
    fake.result.body = "echo: secret-prompt-text";
    const auto failed = frontier.execute_request(request);
    const std::string failed_error = failed.error.value_or("");
    check(failed_error.find("secret-prompt-text") == std::string::npos && failed_error.find(kSentinelKey) == std::string::npos,
          "hygiene: error text does not quote the proxy body");
}

void test_serve_marks_frontier_source() {
    ScriptedLocal local;
    FakeFrontier fake;
    cipher::FrontierBackend frontier(good_config(), fake.transport());
    cipher::RouterBackend router(&local, &frontier, true);
    cipher::ServeOptions options;
    options.allow_remote = true;

    std::istringstream in(R"({"id":"1","text":"hello"})"
                          "\n"
                          R"({"id":"2","text":"Please explain why the sky is blue, step by step."})"
                          "\n");
    std::ostringstream out;
    check(cipher::run_serve(&router, in, out, 30.0, options) == 0, "serve: loop exits cleanly");
    std::istringstream lines(out.str());
    std::string line;
    std::getline(lines, line);
    const auto first = nlohmann::json::parse(line, nullptr, false);
    std::getline(lines, line);
    const auto second = nlohmann::json::parse(line, nullptr, false);
    check(first["status"] == "ok" && first["text"] == "local answer" && !first.contains("source"),
          "serve: local reply has no source", first.dump());
    check(second["status"] == "ok" && second["text"] == "frontier answer" && second["source"] == "frontier",
          "serve: frontier reply carries source=frontier", second.dump());

    // Without allow_remote (router off) the requests are local_only and the router refuses them.
    std::istringstream in2(R"({"id":"3","text":"hello"})" "\n");
    std::ostringstream out2;
    cipher::run_serve(&router, in2, out2, 30.0, cipher::ServeOptions{});
    check(out2.str().find("backend_unavailable") != std::string::npos && fake.calls == 1,
          "serve: without allow_remote the frontier is never reached");
}

// The startup warmup only loads the local model; with the local model down it must not spend a frontier call.
void test_serve_warmup_never_reaches_frontier() {
    DownLocal local;
    FakeFrontier fake;
    cipher::FrontierBackend frontier(good_config(), fake.transport());
    cipher::RouterBackend router(&local, &frontier, true);
    cipher::ServeOptions options;
    options.allow_remote = true;
    options.warmup = true;
    options.warmup_backend = &local;
    std::istringstream in("");
    std::ostringstream out;
    cipher::run_serve(&router, in, out, 30.0, options);
    check(fake.calls == 0, "serve: router-mode warmup goes to the local backend, never the frontier");
}

} // namespace

int main() {
    test_choose_route();
    test_router_sends_hard_prompt_to_frontier();
    test_router_keeps_simple_and_local_only_local();
    test_frontier_answers_when_local_is_down();
    test_frontier_only_without_local_backend();
    test_router_off_never_calls_frontier();
    test_router_capability_blocks_local_only_submit();
    test_fallback_to_local();
    test_request_cap_session();
    test_request_cap_day_resets_next_day();
    test_day_cap_survives_restart();
    test_byte_caps();
    test_router_capped_falls_back_local();
    test_invalid_frontier_config_fails_closed();
    test_config_keys();
    test_secret_hygiene();
    test_serve_marks_frontier_source();
    test_serve_warmup_never_reaches_frontier();
    std::cout << "\n" << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
