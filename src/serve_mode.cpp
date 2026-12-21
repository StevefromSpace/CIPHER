#include "cipher/serve_mode.hpp"

#include "cipher/cipher_core.hpp"
#include "cipher/serve_gate.hpp"
#include "cipher/conversation_history.hpp"
#include "cipher/abilities.hpp"
#include "cipher/notes.hpp"
#include "cipher/tutor.hpp"

#include <nlohmann/json.hpp>

#include <condition_variable>
#include <algorithm>
#include <deque>
#include <exception>
#include <istream>
#include <map>
#include <memory>
#include <mutex>
#include <ostream>
#include <string>
#include <thread>

namespace cipher {
namespace {

using nlohmann::json;

const char* const kBadRequestText = "Sorry, I did not understand that request.";
const char* const kTooLongText = "That was too long for me. Please say it in a shorter way.";
const char* const kUnavailableText = "Sorry, I cannot answer right now.";
const char* const kBusyText = "One moment, please.";
const char* const kTimeoutText = "Sorry, that took too long. Please ask again.";
const char* const kCancelledText = "Okay, stopped.";
const std::size_t kMaxSessions = 4;
const std::size_t kMaxPendingCancels = 64;
const std::size_t kMaxLineBytes = 64 * 1024;  // longer lines are discarded and answered too_long
const std::size_t kMaxQueuedLines = 64;       // further requests are answered busy
const std::size_t kMaxTopicBytes = 100;
const std::size_t kMaxTrackedSessions = 64; // at the cap the least recently used session is evicted

struct TutorState {
    std::string topic;
    std::string level;
    unsigned long long last_used = 0; // LRU stamp
};

// Lines from the reader thread plus cancel ids. Cancel lines never enter the queue.
// A queued line. Rejected lines (oversize, queue full) carry no text, only the status to answer with.
struct QueuedLine {
    std::string text;
    std::string id;
    const char* reject = nullptr; // "too_long" or "busy"; null for a normal request
};

struct Inbox {
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<QueuedLine> lines;
    std::deque<std::string> cancels; // oldest first; only ids that are queued or in flight
    std::string active_id;           // id of the request being handled
    bool has_active = false;
    bool eof = false;
};

// Caller holds the mutex. Removes one pending cancel for `id`; true if there was one.
bool take_cancel(Inbox& inbox, const std::string& id) {
    const auto it = std::find(inbox.cancels.begin(), inbox.cancels.end(), id);
    if (it == inbox.cancels.end()) return false;
    inbox.cancels.erase(it);
    return true;
}

bool has_cancel(const Inbox& inbox, const std::string& id) {
    return std::find(inbox.cancels.begin(), inbox.cancels.end(), id) != inbox.cancels.end();
}

// Caller holds the mutex. A cancel only makes sense for a request that is in flight or still queued.
bool is_known_request(const Inbox& inbox, const std::string& id) {
    if (inbox.has_active && inbox.active_id == id) return true;
    return std::any_of(inbox.lines.begin(), inbox.lines.end(),
                       [&](const QueuedLine& q) { return !q.reject && q.id == id; });
}

struct ServeContext {
    IAssistantBackend* backend;
    double timeout_seconds;
    ServeOptions options;
    ConversationHistory history;
    std::map<std::string, TutorState> states;
    unsigned long long use_clock = 0;
    Inbox inbox;
    // A cancelled backend call cannot be interrupted; it is kept here and joined before the next dispatch.
    std::thread orphan;

    ServeContext(IAssistantBackend* b, double t, const ServeOptions& o)
        : backend(b), timeout_seconds(t), options(o), history(kMaxSessions, o.max_turns) {}
};

void write_line(std::ostream& out, const std::string& id, const std::string& text, const char* status,
                const char* source = nullptr) {
    json reply{{"id", id}, {"text", text}, {"status", status}};
    if (source != nullptr) reply["source"] = source;
    out << reply.dump(-1, ' ', false, json::error_handler_t::replace) << '\n' << std::flush;
}

// Last-resort reply from a catch block: a failed write (closed stream, bad_alloc) must not escape.
void try_write_line(std::ostream& out, const std::string& id, const std::string& text, const char* status) noexcept {
    try {
        write_line(out, id, text, status);
    } catch (...) {
    }
}

// Joins on every exit path, including exceptions, so a joinable std::thread is never destroyed.
struct ThreadJoiner {
    std::thread& thread;
    ~ThreadJoiner() {
        if (thread.joinable()) thread.join();
    }
};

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

// Applies topic/level from the request to in-process state. Returns false when the request is malformed.
// Memory writes are deferred to the caller (persist() before dispatch) so a request that is rejected later in
// handle_line cannot write to the store.
struct PendingPersist {
    std::string topic, level;
};

bool update_state(ServeContext& ctx, const json& request, const std::string& session, PendingPersist& pending) {
    std::string topic, level;
    if (!optional_string(request, "topic", topic) || !optional_string(request, "level", level)) return false;
    if (!level.empty() && !is_tutor_level(level)) return false;
    if (request.contains("level") && level.empty()) return false;
    if (ctx.states.size() >= kMaxTrackedSessions && ctx.states.count(session) == 0) {
        auto oldest = ctx.states.begin();  // evict the least recently used session only
        for (auto it = ctx.states.begin(); it != ctx.states.end(); ++it) {
            if (it->second.last_used < oldest->second.last_used) oldest = it;
        }
        ctx.states.erase(oldest);
    }
    TutorState& state = ctx.states[session];
    state.last_used = ++ctx.use_clock;
    topic = single_line(topic);
    if (!topic.empty() && !is_blank(topic)) {
        state.topic = topic;
        pending.topic = topic;
    }
    if (!level.empty()) {
        state.level = level;
        pending.level = level;
    }
    return true;
}

// {"id":..,"cancel":true}: cancels the in-flight (or still queued) request with that id.
bool parse_cancel(const std::string& line, std::string& id) {
    const json request = json::parse(line, nullptr, false);
    if (!request.is_object() || !request.contains("cancel") || request["cancel"] != true) return false;
    if (!request.contains("id") || !request["id"].is_string()) return false;
    id = request["id"].get<std::string>();
    return true;
}

// Reads one line, keeping at most kMaxLineBytes. Returns false at end of input.
bool read_bounded_line(std::istream& in, std::string& line, bool& oversize) {
    line.clear();
    oversize = false;
    bool any = false;
    char c;
    while (in.get(c)) {
        any = true;
        if (c == '\n') return true;
        if (oversize) continue;
        if (line.size() >= kMaxLineBytes) {
            oversize = true;
            line.clear();
            continue;
        }
        line.push_back(c);
    }
    return any;
}

std::string request_id(const std::string& line) {
    const json request = json::parse(line, nullptr, false);
    if (request.is_object() && request.contains("id") && request["id"].is_string()) return request["id"].get<std::string>();
    return std::string();
}

void enqueue(Inbox& inbox, QueuedLine entry) {
    if (entry.reject == nullptr && inbox.lines.size() >= kMaxQueuedLines) {
        entry.text.clear();
        entry.reject = "busy";
    }
    // Rejections are tiny but still bounded: past one more queue's worth they are dropped.
    if (entry.reject != nullptr && inbox.lines.size() >= 2 * kMaxQueuedLines) return;
    inbox.lines.push_back(std::move(entry));
}

void read_lines(std::istream& in, Inbox& inbox) {
    std::string line;
    bool oversize = false;
    while (read_bounded_line(in, line, oversize)) {
        if (!oversize) {
            line = strip_utf8_bom(line);
            if (is_blank(line)) continue;
        }
        std::string id;
        const std::lock_guard<std::mutex> lock(inbox.mutex);
        if (oversize) {
            enqueue(inbox, QueuedLine{std::string(), std::string(), "too_long"});
        } else if (parse_cancel(line, id)) {
            if (is_known_request(inbox, id)) {
                if (inbox.cancels.size() >= kMaxPendingCancels) inbox.cancels.pop_front(); // evict oldest
                inbox.cancels.push_back(id);
            }
        } else {
            std::string rid = request_id(line);
            enqueue(inbox, QueuedLine{line, rid, nullptr});
        }
        inbox.changed.notify_all();
    }
    const std::lock_guard<std::mutex> lock(inbox.mutex);
    inbox.eof = true;
    inbox.changed.notify_all();
}

struct Flight {
    bool done = false;
    AssistantResponse response;
};

// Runs the backend on a worker so a cancel can abandon it. Returns false when cancelled.
// shortcut: the abandoned call keeps running until its own timeout; the next dispatch joins it first.
bool dispatch(ServeContext& ctx, const std::string& id, const AssistantRequest& request, AssistantResponse& result) {
    if (ctx.orphan.joinable()) ctx.orphan.join();
    Inbox& inbox = ctx.inbox;
    {
        const std::lock_guard<std::mutex> lock(inbox.mutex);
        if (take_cancel(inbox, id)) return false;
    }
    const auto flight = std::make_shared<Flight>();
    IAssistantBackend* backend = ctx.backend;
    std::thread worker([flight, &inbox, backend, request] {
        AssistantResponse response;
        try {
            response = AssistantManager::submit(backend, request);
        } catch (...) {  // an exception leaving a std::thread body would std::terminate
            response = AssistantResponse();
            response.status = AssistantStatus::Unavailable;
        }
        const std::lock_guard<std::mutex> lock(inbox.mutex);
        flight->response = response;
        flight->done = true;
        inbox.changed.notify_all();
    });
    std::unique_lock<std::mutex> lock(inbox.mutex);
    inbox.changed.wait(lock, [&] { return flight->done || has_cancel(inbox, id); });
    if (!flight->done) {
        take_cancel(inbox, id);
        lock.unlock();
        ctx.orphan = std::move(worker);
        return false;
    }
    take_cancel(inbox, id);
    result = flight->response;
    lock.unlock();
    worker.join();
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
    PendingPersist pending;
    if (!shaped || is_blank(request["text"].get<std::string>()) || !optional_string(request, "session", session) ||
        session.empty() || !update_state(ctx, request, session, pending)) {
        write_line(out, id, kBadRequestText, "bad_request");
        return;
    }

    const std::string utterance = request["text"].get<std::string>();
    if (ctx.options.abilities) {
        AbilityContext abilities;
        abilities.memory = ctx.options.memory;
        abilities.notes_dir = ctx.options.notes_dir;
        abilities.files_dir = ctx.options.files_dir;
        abilities.private_file = ctx.options.memory_file;
        abilities.reminders_file = ctx.options.reminders_file;
        abilities.calendar_file = ctx.options.calendar_file;
        abilities.apps_file = ctx.options.apps_file;
        abilities.web_search_url = ctx.options.web_search_url;
        abilities.other_private_files = ctx.options.other_private_files;
        abilities.max_reply_bytes = ctx.options.max_reply_bytes;
        std::string local_reply;
        if (handle_ability(abilities, utterance, local_reply)) {  // no model call, not recorded in history
            write_line(out, id, local_reply, "ok");
            return;
        }
    }
    AssistantRequest backend_request;
    backend_request.timeout_seconds = ctx.timeout_seconds;
    backend_request.local_only = !ctx.options.allow_remote;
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
    // A remote answer may see the memory context, so scrub secrets from it first (owner still decides what is shared).
    std::string memory_context = ctx.options.abilities ? ability_memory_context(ctx.options.memory, utterance) : std::string();
    if (ctx.options.allow_remote) memory_context = redact_secrets(memory_context);
    const ConversationHistory::BuildResult built = ctx.history.build_prompt(
        session,
        tutor_system_prompt(state.topic, state.level, ctx.options.profile) +
            (ctx.options.abilities ? "\n" + memory_context : std::string()),
        utterance, backend_request.budget);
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
    persist(ctx.options.memory, session, "topic", pending.topic);  // only an accepted request may write
    persist(ctx.options.memory, session, "level", pending.level);
    AssistantResponse response;
    if (!dispatch(ctx, id, backend_request, response)) {
        write_line(out, id, kCancelledText, "cancelled"); // never recorded in history
        return;
    }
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
    write_line(out, id, spoken, "ok", response.route == ProcessingRoute::RemoteCloud ? "frontier" : nullptr);
}

} // namespace

int run_serve(IAssistantBackend* backend, std::istream& in, std::ostream& out, double timeout_seconds,
              const ServeOptions& options) {
    ServeContext ctx(backend, timeout_seconds, options);
    IAssistantBackend* const warm_target = options.warmup_backend ? options.warmup_backend : backend;
    if (options.warmup && warm_target != nullptr) {
        // Loads the model before the first real turn. Result ignored, never in history, never fatal.
        AssistantRequest warm;
        warm.timeout_seconds = timeout_seconds;
        warm.prompt = "Reply with one word: ready.";
        warm.local_only = !options.allow_remote;  // the router rejects local_only; it sends this short prompt local
        try {
            AssistantManager::submit(warm_target, warm);
        } catch (...) {
        }
    }
    std::thread reader(read_lines, std::ref(in), std::ref(ctx.inbox));
    const ThreadJoiner join_reader{reader};
    const ThreadJoiner join_orphan{ctx.orphan};  // destroyed first, before the reader is joined
    for (;;) {
        QueuedLine entry;
        {
            std::unique_lock<std::mutex> lock(ctx.inbox.mutex);
            ctx.inbox.changed.wait(lock, [&] { return !ctx.inbox.lines.empty() || ctx.inbox.eof; });
            if (ctx.inbox.lines.empty()) break;
            entry = std::move(ctx.inbox.lines.front());
            ctx.inbox.lines.pop_front();
            ctx.inbox.active_id = entry.id;
            ctx.inbox.has_active = true;
        }
        try {
            if (entry.reject != nullptr) {
                write_line(out, entry.id, entry.reject[0] == 'b' ? kBusyText : kTooLongText, entry.reject);
            } else {
                handle_line(entry.text, ctx, out);
            }
        } catch (...) {  // std::exception or not: the client still gets a clean error for this request
            try_write_line(out, entry.id, kUnavailableText, "backend_unavailable");
        }
        const std::lock_guard<std::mutex> lock(ctx.inbox.mutex);
        take_cancel(ctx.inbox, entry.id); // a leftover cancel must not hit a later request with the same id
        ctx.inbox.has_active = false;
    }
    return 0;  // the joiners above join the orphan, then the reader
}

} // namespace cipher
