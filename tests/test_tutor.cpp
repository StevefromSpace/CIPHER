#include "cipher/memory_commands.hpp"
#include "cipher/serve_mode.hpp"
#include "cipher/tutor.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

int g_failures = 0;

void check(bool condition, const std::string& name, const std::string& reason) {
    if (condition) {
        std::cout << "PASS: " << name << '\n';
    } else {
        std::cerr << "FAIL: " << name << "\n  " << reason << '\n';
        ++g_failures;
    }
}

class ScriptedBackend : public cipher::IAssistantBackend {
public:
    cipher::AssistantResponse reply;
    std::string last_prompt;
    int calls = 0;
    std::string backend_id() const override { return "scripted_backend"; }
    bool is_available() override { return true; }
    cipher::AssistantCapabilities capabilities() const override {
        cipher::AssistantCapabilities caps;
        caps.processing_route = cipher::ProcessingRoute::VerifiedLocal;
        return caps;
    }
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest& request) override {
        last_prompt = request.prompt;
        ++calls;
        return reply;
    }
};

std::string run(ScriptedBackend& backend, const std::string& input, const cipher::ServeOptions& options) {
    std::istringstream in(input);
    std::ostringstream out;
    cipher::run_serve(&backend, in, out, 30.0, options);
    return out.str();
}

std::string read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

void test_prompt_and_sanitizer() {
    const std::string p = cipher::tutor_system_prompt("fractions", "beginner");
    check(p.find("3 short sentences") != std::string::npos && p.find("markdown") != std::string::npos &&
              p.find("fractions") != std::string::npos && p.find("beginner") != std::string::npos,
          "persona: prompt states limits, topic and level", p);
    check(cipher::is_tutor_level("advanced") && !cipher::is_tutor_level("expert"), "persona: level validation", "");

    const std::string md = "## Title\n- **Bold** item `code`\n```cpp\nint x;\n```\nSee https://a.b/c now. _Done_";
    const std::string s = cipher::sanitize_tutor_reply(md, 600);
    check(s == "Title Bold item code See now. Done", "sanitizer: strips markdown, fences, urls", s);

    const std::string two = "First one here. Second one here. Third one here.";
    check(cipher::sanitize_tutor_reply(two, 30) == "First one here.", "sanitizer: cuts at sentence boundary",
          cipher::sanitize_tutor_reply(two, 30));
    check(cipher::sanitize_tutor_reply(two, two.size()) == two, "sanitizer: short reply untouched", "");
    check(cipher::sanitize_tutor_reply("no stop words keep going on", 12) == "no stop", "sanitizer: word fallback",
          cipher::sanitize_tutor_reply("no stop words keep going on", 12));
    const std::string u = cipher::sanitize_tutor_reply("\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 3);
    check(u == "\xC3\xA9", "sanitizer: never splits UTF-8", u);
    check(cipher::sanitize_tutor_reply("```\nonly code\n```", 600).empty(), "sanitizer: code-only reply is empty", "");

    // Code guard: voice output must be plain sentences.
    const std::string real = "The 2018 World Cup was won by France. Here's a simple Python script:\nprint(\"France won\")";
    check(cipher::sanitize_tutor_reply(real, 600) == "The 2018 World Cup was won by France.", "guard: trivia then script",
          cipher::sanitize_tutor_reply(real, 600));
    const std::string inl = "Paris is the capital. Here is the code: print(\"Paris\"). Hope that helps.";
    check(cipher::sanitize_tutor_reply(inl, 600) == "Paris is the capital. Hope that helps.", "guard: inline announce+code",
          cipher::sanitize_tutor_reply(inl, 600));
    const std::string lines = "Sure.\nimport os\ndef f(x):\n#include <stdio.h>\nx => y\nDone here.";
    check(cipher::sanitize_tutor_reply(lines, 600) == "Sure. Done here.", "guard: code-looking lines",
          cipher::sanitize_tutor_reply(lines, 600));
    check(cipher::sanitize_tutor_reply("Here's a simple Python script: print(\"hi\")", 600).empty(),
          "guard: only code announcement is empty", "");
    const std::string prose = "Here is the idea. A fraction is a part of a whole. We import goods daily.";
    check(cipher::sanitize_tutor_reply(prose, 600) == prose, "guard: legitimate prose intact",
          cipher::sanitize_tutor_reply(prose, 600));
}

void test_warmup() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "Hello.";
    cipher::ServeOptions options;
    options.warmup = true;
    const std::string out = run(backend, "{\"id\":\"1\",\"text\":\"hi\"}\n", options);
    const auto j = nlohmann::json::parse(out);
    check(j["id"] == "1" && j["status"] == "ok" && backend.calls == 2, "warmup: one extra backend call, one response",
          out + " calls=" + std::to_string(backend.calls));
    check(backend.last_prompt.find("Reply with one word") == std::string::npos, "warmup: not added to history", backend.last_prompt);
    ScriptedBackend bad;
    bad.reply.status = cipher::AssistantStatus::Timeout;
    std::istringstream in("");
    std::ostringstream o;
    check(cipher::run_serve(&bad, in, o, 30.0, options) == 0 && bad.calls == 1 && o.str().empty(),
          "warmup: failure ignored, startup ok, no output", o.str());
    ScriptedBackend off;
    run(off, "{\"id\":\"1\",\"text\":\"hi\"}\n", cipher::ServeOptions{});
    check(off.calls == 1, "warmup: off by default", std::to_string(off.calls));
}

void test_serve_wiring() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "**Sure.** Visit https://x.y for more. Got it?";
    cipher::ServeOptions options;
    const std::string out = run(backend, "{\"id\":\"1\",\"text\":\"hi\",\"topic\":\"math\",\"level\":\"beginner\"}\n", options);
    const auto j = nlohmann::json::parse(out);
    check(j["status"] == "ok" && j["text"] == "Sure. Visit for more. Got it?", "serve: reply sanitized", out);
    check(backend.last_prompt.find("voice tutor") != std::string::npos &&
              backend.last_prompt.find("Current topic: math") != std::string::npos,
          "serve: prompt carries persona and request topic", backend.last_prompt);

    const std::string bad = run(backend, "{\"id\":\"2\",\"text\":\"hi\",\"level\":\"wizard\"}\n", options);
    check(nlohmann::json::parse(bad)["status"] == "bad_request", "serve: invalid level is bad_request", bad);

    backend.reply.text = "```\nonly code\n```";
    const std::string empty = run(backend, "{\"id\":\"3\",\"text\":\"hi\"}\n", options);
    check(nlohmann::json::parse(empty)["status"] == "backend_unavailable", "serve: empty sanitized reply is unavailable",
          empty);

    backend.reply.text = "One. Two. Three. Four. Five. Six.";
    cipher::ServeOptions small;
    small.max_reply_bytes = 10;
    const std::string capped = run(backend, "{\"id\":\"4\",\"text\":\"hi\"}\n", small);
    check(nlohmann::json::parse(capped)["text"] == "One. Two.", "serve: reply capped", capped);
}

void test_state_persistence() {
    const std::string path = "tutor_test_memory.txt";
    std::remove(path.c_str());
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "Fine.";
    {
        cipher::MemoryCommands memory(path);
        memory.open();
        cipher::ServeOptions options;
        options.memory = &memory;
        run(backend, "{\"id\":\"1\",\"session\":\"s1\",\"text\":\"secret learner words\",\"topic\":\"math\",\"level\":\"advanced\"}\n",
            options);
    }
    const std::string saved = read_file(path);
    check(saved.find("tutor_s1_topic") != std::string::npos && saved.find("tutor_s1_level") != std::string::npos &&
              saved.find("math") != std::string::npos && saved.find("advanced") != std::string::npos,
          "memory: topic and level saved under tutor_<session>_ keys", saved);
    check(saved.find("secret learner words") == std::string::npos && saved.find("Fine.") == std::string::npos,
          "memory: utterances and replies never written", saved);
    std::remove(path.c_str());

    cipher::PermissionPolicy deny;
    deny.add_blacklist_pattern("remember tutor_*");
    cipher::MemoryCommands blocked(path, deny);
    blocked.open();
    cipher::ServeOptions options;
    options.memory = &blocked;
    const std::string out = run(backend, "{\"id\":\"1\",\"session\":\"s1\",\"text\":\"hi\",\"topic\":\"math\"}\n", options);
    check(nlohmann::json::parse(out)["status"] == "ok" && backend.last_prompt.find("Current topic: math") != std::string::npos,
          "memory: deny keeps in-process state working", out);
    check(read_file(path).find("tutor_") == std::string::npos, "memory: deny blocks persistence", read_file(path));
    std::remove(path.c_str());
}

} // namespace

void test_assistant_profile() {
    const std::string prompt = cipher::tutor_system_prompt("math", "beginner", "assistant");
    check(prompt.find("voice assistant") != std::string::npos && prompt.find("tutor") == std::string::npos &&
              prompt.find("learner") == std::string::npos && prompt.find("topic") == std::string::npos,
          "assistant: general persona, no tutor wording", prompt);
    check(prompt.find("Current topic") == std::string::npos && prompt.find("Learner level") == std::string::npos,
          "assistant: ignores topic and level context", prompt);

    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "```\nonly code\n```";
    cipher::ServeOptions options;
    options.profile = "assistant";
    const std::string empty = run(backend, "{\"id\":\"1\",\"text\":\"hi\"}\n", options);
    const auto j = nlohmann::json::parse(empty);
    check(j["status"] == "ok" && j["text"] == "Sorry, I didn't catch an answer for that.",
          "assistant: empty sanitized reply gets polite fallback", empty);
    check(backend.last_prompt.find("voice assistant") != std::string::npos, "assistant: serve uses assistant prompt",
          backend.last_prompt);

    backend.reply.text = "It is **blue**.";
    check(nlohmann::json::parse(run(backend, "{\"id\":\"2\",\"text\":\"sky?\"}\n", options))["text"] == "It is blue.",
          "assistant: sanitizer still applies", "not sanitized");

    options.profile = "tutor";
    backend.reply.text = "```\nonly code\n```";
    check(nlohmann::json::parse(run(backend, "{\"id\":\"3\",\"text\":\"hi\"}\n", options))["status"] ==
              "backend_unavailable",
          "tutor: empty reply still backend_unavailable", "tutor behaviour changed");
}

int main() {
    test_assistant_profile();
    test_prompt_and_sanitizer();
    test_warmup();
    test_serve_wiring();
    test_state_persistence();
    std::cout << (g_failures == 0 ? "all passed\n" : "FAILURES\n");
    return g_failures == 0 ? 0 : 1;
}
