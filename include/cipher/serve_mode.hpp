#ifndef CIPHER_SERVE_MODE_HPP
#define CIPHER_SERVE_MODE_HPP

#include "cipher/assistant_backend.hpp"

#include "cipher/memory_commands.hpp"

#include <cstddef>
#include <iosfwd>
#include <string>
#include <vector>

namespace cipher {

/**
 * @brief `cipher --serve`: JSON Lines request/response loop for an external voice app.
 *
 * One request per line: {"id":"7","session":"s1","text":"..."}; one response per request:
 * {"id":"7","text":"...","status":"ok|bad_request|too_long|busy|timeout|cancelled|backend_unavailable"}.
 * An ok reply the frontier produced (router = on) also carries "source":"frontier"; local replies omit it.
 * {"id":"7","cancel":true} (optional "session", ignored) cancels request 7: it answers `cancelled`, is never
 * recorded in history, and frees the gate. The backend call itself cannot be interrupted; the next dispatch
 * waits for it (bounded by the backend timeout). A cancel line gets no response of its own.
 * `out` carries only these lines. Every failure keeps the loop alive and returns a status with
 * a short speakable text. Blank lines are skipped without a response. Returns 0 at EOF.
 * A null backend answers every valid request with backend_unavailable.
 */
struct ServeOptions {
    std::string profile = "tutor";     // serve_profile
    std::size_t max_turns = 6;        // tutor_max_turns
    std::size_t max_reply_bytes = 600; // tutor_max_reply_bytes
    bool warmup = false;               // serve_warmup; main sets it from config, tests leave it off
    bool allow_remote = false;         // true only with the router: requests may be answered by the frontier
    IAssistantBackend* warmup_backend = nullptr; // router mode: warm the local model directly, never the frontier
    MemoryCommands* memory = nullptr;  // optional; only tutor_<session>_topic/_level are written
    // cipher_abilities = on: local intents (time, memory, notes, read file) answered without a model,
    // and relevant shareable memories added to the prompt. Off = unchanged behaviour.
    bool abilities = false;
    std::string notes_dir;             // notes_dir; empty = note intents off
    std::string files_dir;             // cipher_files_dir; empty = read file off
    std::string memory_file;           // never readable through read file
    std::string web_search_url;        // web_search_url; empty = web search off
    std::string apps_file;             // cipher_apps_file; empty = open <app> off
    std::string reminders_file;        // cipher_reminders_file; empty = reminders off
    std::string calendar_file;         // cipher_calendar_file; empty = calendar off
    std::vector<std::string> other_private_files; // cipher.conf, log, frontier usage file: same rule
};

/**
 * Tutor behaviour: each request is wrapped in the tutor persona plus the session's bounded history,
 * and the reply is sanitized for speech. Optional request fields: "session" (default "default"),
 * "topic" (string), "level" (beginner|intermediate|advanced; anything else is bad_request). Topic and
 * level are kept in process and, when `memory` is set and policy allows, saved under
 * tutor_<session>_topic / tutor_<session>_level. Learner utterances are never persisted.
 */
int run_serve(IAssistantBackend* backend, std::istream& in, std::ostream& out, double timeout_seconds = 30.0,
              const ServeOptions& options = ServeOptions{});

} // namespace cipher

#endif // CIPHER_SERVE_MODE_HPP
