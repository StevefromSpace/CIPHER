#include "cipher/reminders.hpp"

#include "cipher/atomic_file.hpp"
#include "cipher/text_util.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>
#include <vector>

namespace cipher {
namespace {

constexpr std::uintmax_t kMaxFileBytes = 64 * 1024;
constexpr std::size_t kMaxEntries = 100;
constexpr std::size_t kMaxTextBytes = 200;
constexpr long long kMaxDelaySeconds = 30LL * 24 * 3600;

struct Entry { long long due; std::string text; };

bool read_entries(const std::string& file, std::vector<Entry>& out) {
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) return true; // no file yet = no reminders
    if (std::filesystem::file_size(file, ec) > kMaxFileBytes || ec) return false;
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line) && out.size() < kMaxEntries) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        char* end = nullptr;
        const long long due = std::strtoll(line.c_str(), &end, 10);
        if (end != line.c_str() + tab) continue;
        out.push_back({due, line.substr(tab + 1)});
    }
    return true;
}

bool write_entries(const std::string& file, const std::vector<Entry>& entries) {
    std::string body;
    for (const Entry& e : entries) body += std::to_string(e.due) + "\t" + e.text + "\n";
    return write_file_atomically(file, body);
}

std::string clean(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    s = trim(s);
    while (!s.empty() && (s.back() == '.' || s.back() == '!' || s.back() == '?')) s.pop_back();
    if (s.size() > kMaxTextBytes) {
        std::size_t cut = kMaxTextBytes;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s.resize(cut);
    }
    return s;
}

// "in 10 minutes to call mum" -> seconds 600, what "call mum". Accepts "a"/"an" for one.
bool parse_remind(const std::string& text, long long& seconds, std::string& what, std::string& span) {
    const std::string low = to_lower(text);
    const std::string head = "remind me in ";
    if (low.compare(0, head.size(), head) != 0) return false;
    std::istringstream words(text.substr(head.size()));
    std::string number, unit, to;
    if (!(words >> number >> unit >> to) || to_lower(to) != "to") return false;
    long long n = 0;
    const std::string ln = to_lower(number);
    if (ln == "a" || ln == "an") {
        n = 1;
    } else {
        if (ln.empty() || ln.size() > 6 || ln.find_first_not_of("0123456789") != std::string::npos) return false;
        n = std::atoll(ln.c_str());
    }
    std::string u = to_lower(unit);
    if (!u.empty() && u.back() == 's') u.pop_back();
    long long per = 0;
    if (u == "second") per = 1;
    else if (u == "minute") per = 60;
    else if (u == "hour") per = 3600;
    else if (u == "day") per = 86400;
    if (per == 0 || n <= 0 || n * per > kMaxDelaySeconds) return false;
    std::getline(words, what);
    what = clean(what);
    seconds = n * per;
    span = number + " " + unit;
    return !what.empty();
}

} // namespace

bool reminders_intent(const std::string& file, std::time_t now, const std::string& text, std::string& reply) {
    const std::string low = to_lower(trim(text));
    const bool due_poll = text == kDueRemindersUtterance;
    long long seconds = 0;
    std::string what, span;
    const bool add = parse_remind(text, seconds, what, span);
    const bool list = low == "list reminders" || low == "my reminders" || low == "what are my reminders" ||
                      low == "what reminders do i have";
    if (!due_poll && !add && !list) return false;
    if (file.empty()) {
        reply = due_poll ? "" : "Reminders are off. Set cipher_reminders_file in cipher.conf.";
        return true;
    }
    std::vector<Entry> entries;
    if (!read_entries(file, entries)) return reply = "I can't read the reminders file.", true;
    if (add) {
        if (entries.size() >= kMaxEntries) return reply = "You have too many reminders waiting.", true;
        entries.push_back({static_cast<long long>(now) + seconds, what});
        if (!write_entries(file, entries)) return reply = "I couldn't save that reminder.", true;
        reply = "OK, I'll remind you in " + span + " to " + what + ".";
    } else if (list) {
        reply = entries.empty() ? "You have no reminders." : "You have " + std::to_string(entries.size()) + " reminder" +
                                                                (entries.size() == 1 ? "." : "s.");
    } else { // due poll: hand out and drop what is due; keep the rest
        std::vector<Entry> keep;
        reply.clear();
        for (const Entry& e : entries) {
            if (e.due <= static_cast<long long>(now)) reply += (reply.empty() ? "Reminder: " : " Reminder: ") + e.text + ".";
            else keep.push_back(e);
        }
        if (!reply.empty() && !write_entries(file, keep)) reply.clear(); // not saved = not delivered, so it is not lost
    }
    return true;
}

} // namespace cipher
