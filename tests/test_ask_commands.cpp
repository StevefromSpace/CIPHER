#include "cipher/ask_commands.hpp"
#include "cipher/memory_commands.hpp"
#include "cipher/model_tool_loop.hpp"
#include "cipher/tool_registry.hpp"

#include <filesystem>
#include <iostream>
#include <string>

// ---------------------------------------------------------------------------
// test_ask_commands.cpp  —  owner-typed `ask` command (v0.5 local backend)
//
// A scripted backend stands in for a real model, so these tests need no server.
// They check routing of the REPL line, the local_only and no-tools request
// shape, the fail-closed route check, and the printed failure messages.
// ---------------------------------------------------------------------------

namespace {

int g_failures = 0;
int g_passes   = 0;

void pass(const std::string& name) {
    std::cout << "PASS: " << name << '\n';
    ++g_passes;
}

void fail(const std::string& name, const std::string& reason) {
    std::cerr << "FAIL: " << name << "\n  " << reason << '\n';
    ++g_failures;
}

void check(bool condition, const std::string& name, const std::string& reason) {
    if (condition) pass(name);
    else           fail(name, reason);
}

class ScriptedBackend : public cipher::IAssistantBackend {
public:
    cipher::ProcessingRoute route = cipher::ProcessingRoute::VerifiedLocal;
    cipher::AssistantResponse reply;
    int dispatches = 0;
    cipher::AssistantRequest last_request;

    std::string backend_id() const override { return "scripted_backend"; }
    bool is_available() override { return true; }
    cipher::AssistantCapabilities capabilities() const override {
        cipher::AssistantCapabilities caps;
        caps.processing_route = route;
        return caps;
    }
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest& request) override {
        ++dispatches;
        last_request = request;
        return reply;
    }
};

cipher::AssistantResponse ok_reply(const std::string& text) {
    cipher::AssistantResponse resp;
    resp.status = cipher::AssistantStatus::Ok;
    resp.text = text;
    return resp;
}

bool starts_with(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
}

void test_other_lines_are_not_handled() {
    cipher::AskCommands ask(nullptr);
    check(!ask.execute("memory list").handled, "non-ask line: not handled",
          "memory list was handled");
    check(!ask.execute("asking please").handled, "word starting with ask: not handled",
          "'asking please' was handled");
}

void test_disabled_backend_says_how_to_enable() {
    cipher::AskCommands ask(nullptr);
    const cipher::AskCommandResult result = ask.execute("ask hello");
    check(result.handled && result.text.find("llama_model_path") != std::string::npos,
          "disabled: ask explains llama_model_path",
          "text was: " + result.text);
}

void test_bare_ask_prints_usage_without_dispatch() {
    ScriptedBackend backend;
    cipher::AskCommands ask(&backend);
    const cipher::AskCommandResult result = ask.execute("  ask   ");
    check(result.handled && result.text == "Usage: ask <question>",
          "bare ask: prints usage", "text was: " + result.text);
    check(backend.dispatches == 0, "bare ask: no request dispatched",
          "dispatches was " + std::to_string(backend.dispatches));
}

void test_success_sends_local_only_request_without_tools() {
    ScriptedBackend backend;
    backend.reply = ok_reply("pong");
    cipher::AskCommands ask(&backend, 45.0);

    const cipher::AskCommandResult result = ask.execute("ask say pong");
    check(result.handled && result.text == "pong", "success: prints model text",
          "text was: " + result.text);
    check(backend.dispatches == 1, "success: one dispatch", "dispatches was " + std::to_string(backend.dispatches));
    check(backend.last_request.prompt == "say pong", "success: prompt is the typed text only",
          "prompt was: " + backend.last_request.prompt);
    check(backend.last_request.local_only, "success: request is local_only",
          "local_only was false");
    check(!backend.last_request.request_tools, "success: tools are never requested",
          "request_tools was true");
    check(backend.last_request.timeout_seconds == 45.0, "success: timeout is passed through",
          "timeout was " + std::to_string(backend.last_request.timeout_seconds));
}

void test_non_local_route_fails_closed_before_dispatch() {
    ScriptedBackend backend;
    backend.route = cipher::ProcessingRoute::Unknown;
    backend.reply = ok_reply("should never be shown");
    cipher::AskCommands ask(&backend);

    const cipher::AskCommandResult result = ask.execute("ask hello");
    check(backend.dispatches == 0, "non-local route: central validation blocks dispatch",
          "dispatches was " + std::to_string(backend.dispatches));
    check(starts_with(result.text, "ask failed ("), "non-local route: failure is printed",
          "text was: " + result.text);
    check(result.text.find("should never be shown") == std::string::npos,
          "non-local route: backend text is withheld", "backend text leaked");
}

void test_backend_error_is_printed_with_status() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::ConnectionError;
    backend.reply.error = std::string("connection refused");
    cipher::AskCommands ask(&backend);

    const cipher::AskCommandResult result = ask.execute("ask hello");
    check(result.text == "ask failed (" + cipher::to_string(cipher::AssistantStatus::ConnectionError) +
          "): connection refused",
          "backend error: status and message are printed",
          "text was: " + result.text);
}

// ---------------------------------------------------------------------------
// ask --memory: owner-named memory sharing (v0.6)
// ---------------------------------------------------------------------------

const char* const kCanary = "CANARY-7f3a-private-note";

// An opened memory session on a fresh temp file holding one entry, "note", whose text is kCanary.
cipher::MemoryCommands memory_with_canary(const std::string& name, cipher::PermissionPolicy policy = {}) {
    const auto dir = std::filesystem::temp_directory_path() / "cipher_ask_commands_tests";
    std::filesystem::create_directories(dir);
    const auto path = dir / (name + ".txt");
    std::filesystem::remove(path);
    cipher::MemoryCommands memory(path.string(), policy);
    memory.open();
    memory.execute(std::string("remember note ") + kCanary);
    return memory;
}

bool contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

void test_plain_ask_never_attaches_memory() {
    ScriptedBackend backend;
    backend.reply = ok_reply("ok");
    const auto memory = memory_with_canary("plain");
    cipher::AskCommands ask(&backend, 30.0, nullptr, &memory);

    ask.execute("ask what is in note?");
    check(backend.dispatches == 1 && !contains(backend.last_request.prompt, kCanary),
          "plain ask: memory never enters the prompt", "prompt was: " + backend.last_request.prompt);
}

void test_memory_share_sends_named_entry_only() {
    ScriptedBackend backend;
    backend.reply = ok_reply("summary");
    const auto memory = memory_with_canary("share");
    cipher::AskCommands ask(&backend, 30.0, nullptr, &memory);

    const cipher::AskCommandResult result = ask.execute("ask --memory note summarise it");
    check(backend.dispatches == 1 && contains(backend.last_request.prompt, kCanary) &&
              contains(backend.last_request.prompt, "summarise it"),
          "share: prompt holds the named entry and the question", "prompt was: " + backend.last_request.prompt);
    check(backend.last_request.local_only && !backend.last_request.request_tools,
          "share: request is local_only without tools", "request flags changed");
    check(contains(result.text, "Shared memory 'note'") && contains(result.text, "summary"),
          "share: reply says which memory was shared", "text was: " + result.text);
    check(result.shared_memory_id == "note", "share: shared id is reported for the log",
          "id was: " + result.shared_memory_id);
}

void test_memory_flag_parsing() {
    ScriptedBackend backend;
    backend.reply = ok_reply("ok");
    const auto memory = memory_with_canary("parse");
    cipher::AskCommands ask(&backend, 30.0, nullptr, &memory);

    const cipher::AskCommandResult glued = ask.execute("ask --memorynote hi");
    check(glued.shared_memory_id.empty() && !contains(backend.last_request.prompt, kCanary),
          "share: --memory glued to the id is a plain ask", "prompt was: " + backend.last_request.prompt);

    const cipher::AskCommandResult tabbed = ask.execute("ask --memory\tnote\thi");
    check(tabbed.shared_memory_id == "note" && contains(backend.last_request.prompt, kCanary),
          "share: tabs separate the flag, id and question", "text was: " + tabbed.text);
}

void test_memory_share_refuses_before_dispatch() {
    ScriptedBackend backend;
    backend.reply = ok_reply("never");

    cipher::AskCommands no_memory(&backend);
    const cipher::AskCommandResult disabled = no_memory.execute("ask --memory note hi");
    check(contains(disabled.text, "memory_file") && disabled.shared_memory_id.empty() && backend.dispatches == 0,
          "share: disabled memory refuses", "dispatched or wrong text");

    const auto memory = memory_with_canary("refuse");
    cipher::AskCommands ask(&backend, 30.0, nullptr, &memory);
    check(contains(ask.execute("ask --memory missing hi").text, "No memory with id 'missing'") &&
              backend.dispatches == 0,
          "share: unknown id refuses", "dispatched or wrong text");
    check(ask.execute("ask --memory note").text == "Usage: ask --memory <id> <question>" && backend.dispatches == 0,
          "share: missing question prints usage", "dispatched or wrong text");
}

void test_memory_share_respects_policy() {
    ScriptedBackend backend;
    backend.reply = ok_reply("never");
    cipher::PermissionPolicy policy;
    policy.add_blacklist_pattern("share note");
    const auto memory = memory_with_canary("policy", policy);
    cipher::AskCommands ask(&backend, 30.0, nullptr, &memory);

    const cipher::AskCommandResult result = ask.execute("ask --memory note hi");
    check(contains(result.text, "Denied by permission policy") && backend.dispatches == 0,
          "share: blacklisted id is never sent", "text was: " + result.text);
}

void test_memory_share_fails_closed_on_non_local_route() {
    ScriptedBackend backend;
    backend.route = cipher::ProcessingRoute::Unknown;
    backend.reply = ok_reply("never");
    const auto memory = memory_with_canary("route");
    cipher::AskCommands ask(&backend, 30.0, nullptr, &memory);

    const cipher::AskCommandResult result = ask.execute("ask --memory note hi");
    check(backend.dispatches == 0 && starts_with(result.text, "ask failed ("),
          "share: non-local route never receives memory", "text was: " + result.text);
}

void test_memory_share_bypasses_tool_loop() {
    ScriptedBackend backend;
    backend.reply = ok_reply("TOOL_CALL: time.now");
    cipher::ToolRegistry registry;
    int confirmations = 0;
    cipher::ModelToolLoop loop(backend, registry,
                               [&](const std::string&, const std::string&, const std::string&) { ++confirmations; return true; },
                               30.0, cipher::model_offered_tool_ids());
    const auto memory = memory_with_canary("loop");
    cipher::AskCommands ask(&backend, 30.0, &loop, &memory);

    const cipher::AskCommandResult result = ask.execute("ask --memory note hi");
    check(backend.dispatches == 1 && confirmations == 0 && contains(result.text, "TOOL_CALL: time.now"),
          "share: no tools are offered or run with shared memory", "text was: " + result.text);
}

// ---------------------------------------------------------------------------
// runtime_status: one line for the REPL `status` output
// ---------------------------------------------------------------------------

void test_runtime_status_without_backend() {
    cipher::AskCommands ask(nullptr);
    check(ask.runtime_status() == "Ask backend for this session: none configured (ask is disabled)",
          "runtime status: null backend says ask is disabled", "text was: " + ask.runtime_status());
}

void test_runtime_status_backend_without_loop_or_memory() {
    ScriptedBackend backend;
    cipher::AskCommands ask(&backend);
    check(ask.runtime_status() ==
              "Ask backend for this session: scripted_backend (model tool calls: off, memory sharing: off)",
          "runtime status: backend id only, tool calls and memory sharing off",
          "text was: " + ask.runtime_status());
}

void test_runtime_status_with_tool_loop_and_memory() {
    ScriptedBackend backend;
    cipher::ToolRegistry registry;
    cipher::ModelToolLoop loop(backend, registry,
                               [](const std::string&, const std::string&, const std::string&) { return true; },
                               30.0, cipher::model_offered_tool_ids());
    const auto memory = memory_with_canary("runtime");
    cipher::AskCommands ask(&backend, 30.0, &loop, &memory);

    const std::string status = ask.runtime_status();
    check(status == "Ask backend for this session: scripted_backend (model tool calls: on, memory sharing: on)",
          "runtime status: tool calls and memory sharing on", "text was: " + status);
    check(status.find('\n') == std::string::npos, "runtime status: exactly one line",
          "text contained a newline: " + status);
}

void test_runtime_status_memory_disabled_without_file() {
    ScriptedBackend backend;
    const cipher::MemoryCommands memory("", cipher::PermissionPolicy{});
    cipher::AskCommands ask(&backend, 30.0, nullptr, &memory);
    check(ask.runtime_status() ==
              "Ask backend for this session: scripted_backend (model tool calls: off, memory sharing: off)",
          "runtime status: memory object without a file reports sharing off", "text was: " + ask.runtime_status());
}

} // namespace

int main() {
    test_other_lines_are_not_handled();
    test_disabled_backend_says_how_to_enable();
    test_bare_ask_prints_usage_without_dispatch();
    test_success_sends_local_only_request_without_tools();
    test_non_local_route_fails_closed_before_dispatch();
    test_backend_error_is_printed_with_status();
    test_plain_ask_never_attaches_memory();
    test_memory_share_sends_named_entry_only();
    test_memory_flag_parsing();
    test_memory_share_refuses_before_dispatch();
    test_memory_share_respects_policy();
    test_memory_share_fails_closed_on_non_local_route();
    test_memory_share_bypasses_tool_loop();
    test_runtime_status_without_backend();
    test_runtime_status_backend_without_loop_or_memory();
    test_runtime_status_with_tool_loop_and_memory();
    test_runtime_status_memory_disabled_without_file();

    std::cout << "\n" << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
