#include "cipher/memory_commands.hpp"
#include "cipher/serve_mode.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <thread>
#include <sstream>
#include <stdexcept>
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

// Throws a type that is not derived from std::exception on the first call, then answers normally.
class ThrowingBackend : public ScriptedBackend {
public:
    bool throw_std = false;
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest& request) override {
        if (dispatches++ == 0) {
            if (throw_std) throw std::runtime_error("boom");
            throw 42;
        }
        last_request = request;
        return reply;
    }
};

void test_throwing_backend_gets_error_reply_not_abort() {
    for (const bool throw_std : {false, true}) {
        ThrowingBackend backend;
        backend.throw_std = throw_std;
        backend.reply.status = cipher::AssistantStatus::Ok;
        backend.reply.text = "fine";
        bool clean = false;
        const auto r = serve(&backend,
                             "{\"id\":\"a\",\"text\":\"hi\"}\n{\"id\":\"b\",\"text\":\"again\"}\n", &clean);
        const std::string label = throw_std ? "std::exception" : "non-std exception";
        check(clean && r.size() == 2 && r[0]["id"] == "a" && r[0]["status"] == "backend_unavailable" &&
                  r[1]["id"] == "b" && r[1]["status"] == "ok",
              "throwing backend (" + label + "): error reply for that request, loop continues",
              r.empty() ? "none" : r[0].dump());
    }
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

// Blocks in the backend until released, so a cancel can arrive while the request is in flight.
class BlockingBackend : public ScriptedBackend {
public:
    std::mutex m;
    std::condition_variable cv;
    bool started = false;
    bool released = false;
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest& request) override {
        std::unique_lock<std::mutex> lock(m);
        started = true;
        cv.notify_all();
        cv.wait_for(lock, std::chrono::seconds(10), [&] { return released; });
        lock.unlock();
        return ScriptedBackend::execute_request(request);
    }
    void wait_started() {
        std::unique_lock<std::mutex> lock(m);
        cv.wait_for(lock, std::chrono::seconds(10), [&] { return started; });
    }
    void release() {
        const std::lock_guard<std::mutex> lock(m);
        released = true;
        cv.notify_all();
    }
};

// Input that delivers `first`, then (once the backend is busy) `second`, then releases the backend and ends.
class StagedBuf : public std::streambuf {
public:
    StagedBuf(BlockingBackend& b, std::string first, std::string second)
        : backend_(b), first_(std::move(first)), second_(std::move(second)) {}

protected:
    int_type underflow() override {
        if (stage_ == 0) {
            buf_ = first_;
        } else if (stage_ == 1) {
            backend_.wait_started();
            buf_ = second_;
        } else {
            // Give the serve loop time to see the cancel before the backend can finish (otherwise a race).
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            backend_.release();
            return traits_type::eof();
        }
        ++stage_;
        setg(&buf_[0], &buf_[0], &buf_[0] + buf_.size());
        return traits_type::to_int_type(buf_[0]);
    }

private:
    BlockingBackend& backend_;
    std::string first_, second_, buf_;
    int stage_ = 0;
};

void test_cancel_in_flight_request() {
    BlockingBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "late answer";
    StagedBuf buf(backend, "{\"id\":\"1\",\"session\":\"s\",\"text\":\"hi\"}\n{\"id\":\"2\",\"session\":\"s\",\"text\":\"again\"}\n",
                  "{\"id\":\"1\",\"session\":\"s\",\"cancel\":true}\n");
    std::istream in(&buf);
    std::ostringstream out;
    cipher::run_serve(&backend, in, out);
    std::vector<nlohmann::json> r;
    std::istringstream lines(out.str());
    std::string line;
    while (std::getline(lines, line)) r.push_back(nlohmann::json::parse(line, nullptr, false));
    check(r.size() == 2 && r[0]["id"] == "1" && r[0]["status"] == "cancelled" && !r[0]["text"].get<std::string>().empty(),
          "cancel: in-flight request answers cancelled", out.str());
    check(r.size() == 2 && r[1]["id"] == "2" && r[1]["status"] == "ok", "cancel: gate freed, next request is served",
          out.str());
}

void test_cancelled_turn_not_in_history() {
    BlockingBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "late answer";
    StagedBuf buf(backend, "{\"id\":\"1\",\"session\":\"s\",\"text\":\"SECRET-CANCELLED\"}\n{\"id\":\"2\",\"session\":\"s\",\"text\":\"next\"}\n",
                  "{\"id\":\"1\",\"cancel\":true}\n");
    std::istream in(&buf);
    std::ostringstream out;
    cipher::run_serve(&backend, in, out);
    check(backend.last_request.prompt.find("SECRET-CANCELLED") == std::string::npos,
          "cancel: cancelled turn never reaches ConversationHistory", backend.last_request.prompt);
}

void test_cancel_before_dispatch_and_unknown_cancel() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "ok";
    bool clean = false;
    auto r = serve(&backend, "{\"id\":\"1\",\"text\":\"hi\"}\n{\"id\":\"1\",\"cancel\":true}\n", &clean);
    // Reader may see the cancel before or after the request ran; either is a valid single response.
    check(clean && r.size() == 1 && (r[0]["status"] == "cancelled" || r[0]["status"] == "ok"),
          "cancel: queued cancel yields exactly one response", r.empty() ? "none" : r[0].dump());
    r = serve(&backend, "{\"id\":\"9\",\"cancel\":true}\n{\"id\":\"2\",\"text\":\"hi\"}\n", &clean);
    check(clean && r.size() == 1 && r[0]["id"] == "2" && r[0]["status"] == "ok",
          "cancel: unknown id is ignored with no response", r.empty() ? "none" : r[0].dump());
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

void test_oversize_line_is_discarded_and_answered_too_long() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "ok";
    bool clean = false;
    const std::string huge(200 * 1024, 'a');
    const auto r = serve(&backend, huge + "\n{\"id\":\"2\",\"text\":\"hi\"}\n", &clean);
    check(clean && r.size() == 2 && r[0]["status"] == "too_long" && r[1]["id"] == "2" && r[1]["status"] == "ok" &&
              backend.dispatches == 1,
          "line cap: oversize line answered too_long, next line still served", r.empty() ? "none" : r[0].dump());
}

void test_queue_cap_answers_busy() {
    BlockingBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "ok";
    std::string input;
    const int total = 101;
    for (int i = 0; i < total; ++i) input += "{\"id\":\"" + std::to_string(i) + "\",\"text\":\"hi\"}\n";
    StagedBuf buf(backend, input, "\n");
    std::istream in(&buf);
    std::ostringstream out;
    cipher::run_serve(&backend, in, out);
    int ok = 0, busy = 0;
    std::istringstream lines(out.str());
    std::string line;
    while (std::getline(lines, line)) {
        const auto j = nlohmann::json::parse(line, nullptr, false);
        if (j["status"] == "ok") ++ok;
        if (j["status"] == "busy") ++busy;
    }
    check(ok + busy == total && busy >= 30 && ok <= 65, "queue cap: excess requests answered busy",
          "ok=" + std::to_string(ok) + " busy=" + std::to_string(busy));
}

void test_stale_cancel_does_not_hit_later_request() {
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "ok";
    bool clean = false;
    const auto r = serve(&backend, "{\"id\":\"1\",\"cancel\":true}\n{\"id\":\"1\",\"text\":\"hi\"}\n", &clean);
    check(clean && r.size() == 1 && r[0]["status"] == "ok" && backend.dispatches == 1,
          "cancel: id not queued or in flight is dropped, later same-id request runs", r.empty() ? "none" : r[0].dump());
}

} // namespace

// L5: a rejected request must not write tutor_<session>_* keys into the memory store.
void test_rejected_requests_do_not_persist_state() {
    const auto file = std::filesystem::temp_directory_path() / "cipher_serve_persist_test.json";
    std::filesystem::remove(file);
    cipher::MemoryCommands memory(file.string());
    memory.open();
    cipher::ServeOptions options;
    options.memory = &memory;
    const auto recalled = [&](const char* key) { return memory.execute(std::string("recall ") + key).text; };
    const auto stored = [&](const char* key) { return recalled(key).find("No memory with id") == std::string::npos; };

    ScriptedBackend backend;
    const std::string big(cipher::ContextBudget{}.max_prompt_bytes + 1, 'a');
    serve(&backend, "{\"id\":\"1\",\"session\":\"s1\",\"topic\":\"loops\",\"level\":\"beginner\",\"text\":\"" + big + "\"}\n",
          nullptr, options);
    serve(nullptr, "{\"id\":\"2\",\"session\":\"s2\",\"topic\":\"loops\",\"text\":\"hi\"}\n", nullptr, options);
    check(!stored("tutor_s1_topic") && !stored("tutor_s1_level") && !stored("tutor_s2_topic"),
          "persist: too_long and backend_unavailable requests write nothing", recalled("tutor_s1_topic"));

    serve(&backend, "{\"id\":\"3\",\"session\":\"s3\",\"topic\":\"loops\",\"level\":\"beginner\",\"text\":\"hi\"}\n",
          nullptr, options);
    check(stored("tutor_s3_topic") && stored("tutor_s3_level") && backend.dispatches == 1,
          "persist: an accepted request still persists topic and level", recalled("tutor_s3_topic"));
    std::filesystem::remove(file);
}

// Feeds one line at a time, waiting until the backend has answered the previous line, so the 64-line
// queue cap never answers busy (the reader thread would otherwise outrun the loop on slow CI machines).
class PacedBackend : public ScriptedBackend {
public:
    std::atomic<int> done{0};
    std::vector<std::string> prompts;
    cipher::AssistantResponse execute_request(const cipher::AssistantRequest& request) override {
        cipher::AssistantResponse r = ScriptedBackend::execute_request(request);
        prompts.push_back(request.prompt);
        ++done;
        return r;
    }
};

class PacedLines : public std::streambuf {
public:
    PacedLines(std::vector<std::string> lines, const std::atomic<int>& done) : lines_(std::move(lines)), done_(done) {}

protected:
    int_type underflow() override {
        if (next_ >= lines_.size()) return traits_type::eof();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (done_.load() < static_cast<int>(next_) && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        current_ = lines_[next_++];
        setg(&current_[0], &current_[0], &current_[0] + current_.size());
        return traits_type::to_int_type(current_[0]);
    }

private:
    std::vector<std::string> lines_;
    const std::atomic<int>& done_;
    std::size_t next_ = 0;
    std::string current_;
};

void test_session_cap_evicts_only_the_oldest() {
    PacedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "ok";
    std::vector<std::string> lines;
    for (int i = 0; i < 65; ++i) {
        lines.push_back("{\"id\":\"" + std::to_string(i) + "\",\"session\":\"s" + std::to_string(i) +
                        "\",\"topic\":\"topic" + std::to_string(i) + "x\",\"text\":\"hi\"}\n");
    }
    lines.push_back("{\"id\":\"a\",\"session\":\"s1\",\"text\":\"again\"}\n");
    lines.push_back("{\"id\":\"b\",\"session\":\"s0\",\"text\":\"again\"}\n");
    PacedLines buffer(lines, backend.done);
    std::istream in(&buffer);
    std::ostringstream out;
    cipher::run_serve(&backend, in, out, 30.0, cipher::ServeOptions{});
    const auto& p = backend.prompts;
    check(p.size() == 67 && p[65].find("topic1x") != std::string::npos, "lru: a surviving session is not wiped at the cap",
          out.str().substr(0, 400));
    check(p.size() == 67 && p[66].find("topic0x") == std::string::npos, "lru: the oldest session was evicted", "");
}

void test_remote_memory_context_is_redacted() {
    const auto file = std::filesystem::temp_directory_path() / "cipher_serve_redact_test.json";
    std::filesystem::remove(file);
    cipher::MemoryCommands memory(file.string());
    memory.open();
    memory.execute("remember car my parking password = hunter22");
    cipher::ServeOptions options;
    options.memory = &memory;
    options.abilities = true;
    ScriptedBackend backend;
    backend.reply.status = cipher::AssistantStatus::Ok;
    backend.reply.text = "ok";
    const std::string line = "{\"id\":\"1\",\"text\":\"where is my parking\"}\n";
    serve(&backend, line, nullptr, options);
    check(backend.last_request.prompt.find("hunter22") != std::string::npos, "redact: local prompt keeps memory as is", "");
    options.allow_remote = true;
    serve(&backend, line, nullptr, options);
    check(backend.last_request.prompt.find("hunter22") == std::string::npos && backend.last_request.prompt.find("parking") != std::string::npos,
          "redact: remote-capable prompt scrubs secrets from memory context", backend.last_request.prompt);
    std::filesystem::remove(file);
}

int main() {
    test_session_cap_evicts_only_the_oldest();
    test_remote_memory_context_is_redacted();
    test_rejected_requests_do_not_persist_state();
    test_ok_reply_echoes_id();
    test_bad_requests_never_dispatch_or_crash();
    test_blank_lines_are_skipped_and_loop_continues();
    test_too_long_never_dispatches();
    test_backend_failures_report_unavailable();
    test_throwing_backend_gets_error_reply_not_abort();
    test_timeout_status_is_reported();
    test_timeout_seconds_reach_the_backend();
    test_busy_when_request_in_flight();
    test_utf8_and_escapes_round_trip();
    test_cancel_in_flight_request();
    test_cancelled_turn_not_in_history();
    test_cancel_before_dispatch_and_unknown_cancel();
    test_oversize_line_is_discarded_and_answered_too_long();
    test_queue_cap_answers_busy();
    test_stale_cancel_does_not_hit_later_request();
    std::cout << "\n" << g_passes << " passed, " << g_failures << " failed\n";
    return g_failures == 0 ? 0 : 1;
}
