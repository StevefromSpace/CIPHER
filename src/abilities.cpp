#include "cipher/abilities.hpp"
#include "cipher/calendar.hpp"
#include "cipher/reminders.hpp"
#include "cipher/system_status.hpp"
#include "cipher/web_search.hpp"
#include "cipher/text_util.hpp"

#include "cipher/filesystem_tools.hpp"
#include "cipher/notes.hpp"
#include "cipher/tool_registry.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>
#include <vector>

namespace cipher {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxIntentBytes = 2000;     // longer utterances go to the model
constexpr std::size_t kMaxNotesScanned = 200;
constexpr std::uintmax_t kMaxNoteFileBytes = 64 * 1024;
constexpr std::size_t kMaxRecalled = 3;
constexpr std::size_t kMaxContextWords = 6;

std::string trim(const std::string& s, const char* chars = " \t\r\n.?!,:") {
    const auto first = s.find_first_not_of(chars);
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(chars) - first + 1);
}

// When `text` (lowercased, trimmed) starts with one of `prefixes`, `rest` gets the original-case remainder.
bool strip_prefix(const std::string& text, std::initializer_list<const char*> prefixes, std::string& rest) {
    const std::string low = to_lower(text);
    for (const char* p : prefixes) {
        const std::string prefix(p);
        if (low.compare(0, prefix.size(), prefix) == 0) {
            rest = trim(text.substr(prefix.size()));
            return true;
        }
    }
    return false;
}

// Speakable: control characters become spaces, and the text is cut to `cap` bytes on a UTF-8 boundary.
std::string speakable(std::string s, std::size_t cap) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    if (s.size() <= cap) return s;
    std::size_t cut = cap;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + "...";
}

std::string clock_text(const char* format) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char buffer[64] = {};
    std::strftime(buffer, sizeof buffer, format, &local);
    return buffer;
}

// Parses "id [category]: content" lines from MemoryCommands search output.
struct Hit {
    std::string id, content;
};
std::vector<Hit> search(MemoryCommands& memory, const std::string& keyword) {
    std::vector<Hit> hits;
    const MemoryCommandResult result = memory.execute("search " + keyword);
    std::istringstream lines(result.text);
    std::string line;
    while (std::getline(lines, line)) {
        const auto bracket = line.find(" [");
        const auto colon = line.find("]: ");
        if (bracket == std::string::npos || colon == std::string::npos || colon < bracket) continue;
        hits.push_back({line.substr(0, bracket), line.substr(colon + 3)});
    }
    return hits;
}

bool memory_intent(MemoryCommands* memory, const std::string& text, std::string& reply) {
    std::string rest;
    if (strip_prefix(text, {"remember that ", "remember "}, rest)) {
        if (memory == nullptr) return reply = "Memory is off. Set memory_file in cipher.conf.", true;
        if (rest.empty()) return reply = "What should I remember?", true;
        const std::string id = note_slug(rest);
        const std::string result = memory->execute("remember " + id + " " + rest).text;
        const bool ok = result.rfind("Remembered", 0) == 0 || result.rfind("Updated", 0) == 0;
        reply = ok ? "Okay, I'll remember that." : "I couldn't remember that: " + result;
        return true;
    }
    if (strip_prefix(text, {"what do you remember about ", "what do you know about "}, rest)) {
        if (memory == nullptr) return reply = "Memory is off. Set memory_file in cipher.conf.", true;
        const std::vector<Hit> hits = rest.empty() ? std::vector<Hit>{} : search(*memory, rest);
        if (hits.empty()) return reply = "I don't remember anything about that.", true;
        reply = "I remember: ";
        for (std::size_t i = 0; i < hits.size() && i < kMaxRecalled; ++i) reply += (i ? "; " : "") + hits[i].content;
        reply += ".";
        return true;
    }
    if (strip_prefix(text, {"forget about ", "forget that ", "forget "}, rest)) {
        if (memory == nullptr) return reply = "Memory is off. Set memory_file in cipher.conf.", true;
        const std::vector<Hit> hits = rest.size() < 3 ? std::vector<Hit>{} : search(*memory, rest);
        if (hits.empty()) return reply = "I don't have a memory about that.", true;
        if (hits.size() > 1) return reply = "That matches several memories. Please be more specific.", true; // fail closed
        const std::string result = memory->execute("forget " + hits[0].id).text;
        reply = result.rfind("Forgot", 0) == 0 ? "Forgot it." : "I couldn't forget that: " + result;
        return true;
    }
    return false;
}

// "when is my exam" -> the matching memory. Unhandled when nothing matches, so the model still gets it.
bool when_intent(MemoryCommands* memory, const std::string& text, std::string& reply) {
    std::string rest;
    if (memory == nullptr || !strip_prefix(text, {"when is my ", "when's my "}, rest) || rest.size() < 3) return false;
    std::string found;
    std::size_t count = 0;
    for (const Hit& hit : search(*memory, rest)) {
        if (hit.id.rfind("tutor_", 0) == 0 || count >= kMaxRecalled) continue;
        found += (count++ ? "; " : "") + hit.content;
    }
    if (count == 0) return false;
    reply = "I remember: " + found + ".";
    return true;
}

bool clock_intent(const std::string& text, std::string& reply) {
    const std::string low = to_lower(trim(text));
    for (const char* q : {"what time is it", "what's the time", "what is the time", "tell me the time"}) {
        if (low.rfind(q, 0) == 0) return reply = clock_text("It's %H:%M."), true;
    }
    for (const char* q : {"what's the date", "what is the date", "what day is it", "what's today's date",
                          "what is today's date", "what's today"}) {
        if (low.rfind(q, 0) == 0) return reply = clock_text("Today is %A, %d %B %Y."), true;
    }
    return false;
}

// Body of a note file without its frontmatter.
std::string note_body(const std::string& content) {
    if (content.rfind("---", 0) != 0) return content;
    const auto end = content.find("\n---", 3);
    return end == std::string::npos ? content : trim(content.substr(end + 4), " \t\r\n");
}

bool notes_intent(const AbilityContext& ctx, const std::string& text, std::string& reply) {
    std::string rest;
    if (strip_prefix(text, {"take a note that ", "take a note ", "make a note that ", "make a note ", "note that "},
                     rest)) {
        if (ctx.notes_dir.empty()) return reply = "Notes are off. Set notes_dir in cipher.conf.", true;
        if (rest.empty()) return reply = "What should the note say?", true;
        const NoteResult result = NotesExporter(ctx.notes_dir).write("voice", {"cipher"}, rest, rest);
        reply = result.ok ? "Noted." : "I couldn't save the note.";
        return true;
    }
    if (strip_prefix(text, {"read my notes about ", "read my note about ", "read my notes on "}, rest)) {
        if (ctx.notes_dir.empty()) return reply = "Notes are off. Set notes_dir in cipher.conf.", true;
        const std::string needle = to_lower(rest);
        std::error_code ec;
        std::size_t scanned = 0;
        if (!needle.empty()) {
            for (fs::directory_iterator it(ctx.notes_dir, ec), end; !ec && it != end && scanned < kMaxNotesScanned;
                 it.increment(ec), ++scanned) {
                std::error_code fe;
                if (!it->is_regular_file(fe) || it->is_symlink(fe) || it->path().extension() != ".md") continue;
                if (it->file_size(fe) > kMaxNoteFileBytes || fe) continue;
                std::ifstream in(it->path(), std::ios::binary);
                std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                content.resize(std::min<std::size_t>(content.size(), kMaxNoteFileBytes));
                const std::string body = note_body(content);
                if (to_lower(body).find(needle) == std::string::npos) continue;
                reply = "Your note says: " + speakable(redact_secrets(body), ctx.max_reply_bytes);
                return true;
            }
        }
        reply = "I found no note about that.";
        return true;
    }
    return false;
}

bool file_intent(const AbilityContext& ctx, const std::string& text, std::string& reply) {
    std::string path;
    if (!strip_prefix(text, {"read file ", "read the file "}, path)) return false;
    if (ctx.files_dir.empty()) return reply = "File reading is off. Set cipher_files_dir in cipher.conf.", true;
    // Reuses filesystem.read: canonical confinement to the folder, private-file deny, 64 KiB cap, read-only.
    ToolRegistry registry;
    std::vector<std::string> private_files;
    if (!ctx.private_file.empty()) private_files.push_back(ctx.private_file);
    private_files.insert(private_files.end(), ctx.other_private_files.begin(), ctx.other_private_files.end());
    register_filesystem_tools(registry, ctx.files_dir, private_files);
    const ToolResult result = registry.invoke("filesystem.read", path, path, CallOrigin::Owner);
    if (result.outcome != ToolOutcome::Completed) return reply = "I can't read that file.", true;
    reply = speakable(redact_secrets(result.output), ctx.max_reply_bytes);
    if (trim(reply, " \t").empty()) reply = "That file is empty.";
    return true;
}

} // namespace

bool handle_ability(const AbilityContext& ctx, const std::string& utterance, std::string& reply) {
    if (utterance.size() > kMaxIntentBytes) return false;
    const std::string text = trim(utterance, " \t\r\n");
    return clock_intent(text, reply) || system_status_intent(to_lower(text), reply) ||
           reminders_intent(ctx.reminders_file, ctx.now ? ctx.now() : std::time(nullptr), text, reply) ||
           calendar_intent(ctx.calendar_file, ctx.now ? ctx.now() : std::time(nullptr), text, ctx.max_reply_bytes,
                           reply) ||
           apps_intent(ctx.apps_file, ctx.launcher, text, reply) ||
           web_search_intent(ctx.web_search_url, ctx.fetcher, text, ctx.max_reply_bytes, reply) || memory_intent(ctx.memory, text, reply) ||
           when_intent(ctx.memory, text, reply) || notes_intent(ctx, text, reply) ||
           file_intent(ctx, text, reply);
}

std::string ability_memory_context(MemoryCommands* memory, const std::string& utterance) {
    if (memory == nullptr || utterance.size() > kMaxIntentBytes) return {};
    std::istringstream words(to_lower(utterance));
    std::string word;
    std::set<std::string> ids;
    std::string context;
    std::size_t used = 0;
    while (words >> word && used < kMaxContextWords && ids.size() < kMaxRecalled) {
        word = trim(word, " \t.?!,:;'\"()");
        if (word.size() < 4) continue; // skips "the", "is", "my"...
        ++used;
        for (const Hit& hit : search(*memory, word)) {
            if (hit.id.rfind("tutor_", 0) == 0) continue; // serve session state, not an owner fact
            if (ids.size() >= kMaxRecalled || !ids.insert(hit.id).second) continue;
            std::string shared;
            if (memory->share(hit.id, shared)) context += "- " + speakable(shared, 200) + "\n"; // honours memory_deny share
        }
    }
    return context.empty() ? context : "Things the owner asked you to remember:\n" + context;
}

} // namespace cipher
