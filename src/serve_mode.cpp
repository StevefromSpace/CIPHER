#include "cipher/serve_mode.hpp"

#include "cipher/cipher_core.hpp"
#include "cipher/serve_gate.hpp"
#include "cipher/conversation_history.hpp"
#include "cipher/tutor.hpp"

#include <nlohmann/json.hpp>

#include <exception>
#include <istream>
#include <map>
#include <ostream>
#include <string>

namespace cipher {
namespace {

using nlohmann::json;

const char* const kBadRequestText = "Sorry, I did not understand that request.";
const char* const kTooLongText = "That was too long for me. Please say it in a shorter way.";
const char* const kUnavailableText = "Sorry, I cannot answer right now.";
const char* const kBusyText = "One moment, please.";
const char* const kTimeoutText = "Sorry, that took too long. Please ask again.";
const std::size_t kMaxSessions = 4;
const std::size_t kMaxTopicBytes = 100;
const std::size_t kMaxTrackedSessions = 64; // shortcut: wipe-all at the cap, S4 adds real LRU

struct TutorState {
    std::string topic;
    std::string level;
};

struct ServeContext {
    IAssistantBackend* backend;
    double timeout_seconds;
    ServeOptions options;
    ConversationHistory history;
    std::map<std::string, TutorState> states;

    ServeContext(IAssistantBackend* b, double t, const ServeOptions& o)
        : backend(b), timeout_seconds(t), options(o), history(kMaxSessions, o.max_turns) {}
};

void write_line(std::ostream& out, const std::string& id, const std::string& text, const char* status) {
    const json reply{{"id", id}, {"text", text}, {"status", status}};
    out << reply.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << std::flush;
}

bool is_blank(const std::string& line) {
    return line.find_first_not_of(" \t\r\n") == std::string::npos;
}

// Optional string field: true when absent or a string (stored in `value`).
bool optional_string(const json& request, const char* key, std::string& value) {
    if (!request.contains(key)) return true;
    if (!request[key].is_string()) return false;
    value = request[key].get<std::string>();
    return true;
}

std::string single_line(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    return s.substr(0, kMaxTopicBytes);
}

// Memory refusal (policy deny, bad id, disabled) is fine: in-process state still works.
void persist(MemoryCommands* memory, const std::string& session, const char* field, const std::string& value) {
    if (memory == nullptr || value.empty()) return;
    const std::string key = "tutor_" + session + "_" + field;
    if (!MemoryStore::is_valid_id(key)) return;
    memory->execute("remember " + key + " " + value);
}

// Applies topic/level from the request. Returns false when the request is malformed.
bool update_state(ServeContext& ctx, const json& request, const std::string& session) {
    std::string topic, level;
    if (!optional_string(request, "topic", topic) || !optional_string(request, "level", level)) return false;
    if (!level.empty() && !is_tutor_level(level)) return false;
    if (request.contains("level") && level.empty()) return false;
    if (ctx.states.size() >= kMaxTrackedSessions && ctx.states.count(session) == 0) ctx.states.clear();
    TutorState& state = ctx.states[session];
    topic = single_line(topic);
    if (!topic.empty() && !is_blank(topic)) {
        state.topic = topic;
        persist(ctx.options.memory, session, "topic", topic);
    }
    if (!level.empty()) {
        state.level = level;
        persist(ctx.options.memory, session, "level", level);
    }
    return true;
}

// Answers one non-blank line. May throw on unexpected errors; run_serve turns those into a status.
void handle_line(const std::string& line, ServeContext& ctx, std::ostream& out) {
    const json request = json::parse(line, nullptr, false);
    const bool shaped = request.is_object() && request.contains("id") && request["id"].is_string() &&
                        request.contains("text") && request["text"].is_string();
    const bool has_id = request.is_object() && request.contains("id") && request["id"].is_string();
    const std::string id = has_id ? request["id"].get<std::string>() : std::string();
    std::string session = "default";
    if (!shaped || is_blank(request["text"].get<std::string>()) || !optional_string(request, "session", session) ||
        session.empty() || !update_state(ctx, request, session)) {
        write_line(out, id, kBadRequestText, "bad_request");
        return;
    }

    const std::string utterance = request["text"].get<std::string>();
    AssistantRequest backend_request;
    backend_request.timeout_seconds = ctx.timeout_seconds;
    if (utterance.size() > backend_request.budget.max_prompt_bytes) {
        write_line(out, id, kTooLongText, "too_long");
        return;
    }
    if (ctx.backend == nullptr) {
        write_line(out, id, kUnavailableText, "backend_unavailable");
        return;
    }

    backend_request.budget.max_history_turns = ctx.options.max_turns;
    const TutorState& state = ctx.states[session];
    const ConversationHistory::BuildResult built = ctx.history.build_prompt(
        session, tutor_system_prompt(state.topic, state.level, ctx.options.profile), utterance, backend_request.budget);
    if (!built.ok) {
        write_line(out, id, kTooLongText, "too_long");
        return;
    }
    backend_request.prompt = built.prompt;

    const ServeGate gate;
    if (!gate.acquired()) {
        write_line(out, id, kBusyText, "busy");
        return;
    }
    const AssistantResponse response = AssistantManager::submit(ctx.backend, backend_request);
    const std::string spoken = response.is_ok() ? sanitize_tutor_reply(response.text, ctx.options.max_reply_bytes)
                                                : std::string();
    if (response.status == AssistantStatus::Timeout) {
        write_line(out, id, kTimeoutText, "timeout");
        return;
    }
    const ServeProfile* profile = find_serve_profile(ctx.options.profile);
    if (spoken.empty() && !(response.is_ok() && profile && profile->empty_reply)) {
        write_line(out, id, kUnavailableText, "backend_unavailable");
        return;
    }
    if (spoken.empty()) {  // assistant profile: polite fallback, not recorded in history
        write_line(out, id, profile->empty_reply, "ok");
        return;
    }
    ctx.history.add_turn(session, utterance, spoken);
    write_line(out, id, spoken, "ok");
}

} // namespace

int run_serve(IAssistantBackend* backend, std::istream& in, std::ostream& out, double timeout_seconds,
              const ServeOptions& options) {
    ServeContext ctx(backend, timeout_seconds, options);
    if (options.warmup && backend != nullptr) {
        // Loads the model before the first real turn. Result ignored, never in history, never fatal.
        AssistantRequest warm;
        warm.timeout_seconds = timeout_seconds;
        warm.prompt = "Reply with one word: ready.";
        try {
            AssistantManager::submit(backend, warm);
        } catch (const std::exception&) {
        }
    }
    std::string line;
    while (std::getline(in, line)) {
        line = strip_utf8_bom(line);
        if (is_blank(line)) continue;
        try {
            handle_line(line, ctx, out);
        } catch (const std::exception&) {
            write_line(out, "", kUnavailableText, "backend_unavailable");
        }
    }
    return 0;
}

} // namespace cipher
