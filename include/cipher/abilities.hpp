#ifndef CIPHER_ABILITIES_HPP
#define CIPHER_ABILITIES_HPP

// Serve-mode local abilities (cipher_abilities = on), answered without a model call.
// Writes go only to the existing memory store and notes folder, through their own checks.
// read file is read-only, inside cipher_files_dir, size-capped and redacted. System status is read-only. No shell.
// The only network use is web search (web_search_url, off by default): the query goes to that one host.
// Content is never logged.

#include "cipher/apps.hpp"
#include "cipher/memory_commands.hpp"
#include "cipher/web_search.hpp"

#include <cstddef>
#include <ctime>
#include <functional>
#include <string>
#include <vector>

namespace cipher {

struct AbilityContext {
    MemoryCommands* memory = nullptr; // null = memory intents off
    std::string notes_dir;            // empty = note intents off
    std::string files_dir;            // cipher_files_dir; empty = read file off
    std::string private_file;         // memory file; never readable through read file
    std::vector<std::string> other_private_files; // cipher.conf, log, frontier usage file, reminders: same rule
    std::string reminders_file;       // cipher_reminders_file; empty = reminders off
    std::string calendar_file;        // cipher_calendar_file; empty = calendar off
    std::string apps_file;            // cipher_apps_file; empty = open <app> off
    std::string web_search_url;       // web_search_url (https, has {query}); empty = web search off
    WebFetcher fetcher;               // test hook; null = http_get
    AppLauncher launcher;             // test hook; null = launch_target
    std::function<std::time_t()> now; // test hook; null = system clock
    std::size_t max_reply_bytes = 600;
};

// True when the utterance is a local intent; `reply` then holds the speakable answer.
bool handle_ability(const AbilityContext& ctx, const std::string& utterance, std::string& reply);

// Up to 3 memories sharing a word with the utterance that policy lets a model see; empty when none.
std::string ability_memory_context(MemoryCommands* memory, const std::string& utterance);

} // namespace cipher

#endif // CIPHER_ABILITIES_HPP
