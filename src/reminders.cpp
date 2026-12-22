#include "cipher/reminders.hpp"

#include "cipher/atomic_file.hpp"
#include "cipher/text_util.hpp"

#include <cstdint>
#include <cstdio>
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

// Speech-to-text often spells small numbers out. Returns 0 when `word` is not a usable count.
long long parse_count(const std::string& word) {
    const std::string low = to_lower(word);
    if (low == "a" || low == "an") return 1;
    static const char* const names[] = {"one", "two", "three", "four", "five", "six", "seven", "eight",
                                        "nine", "ten", "eleven", "twelve"};
    for (int i = 0; i < 12; ++i) {
        if (low == names[i]) return i + 1;
    }
    if (low == "fifteen") return 15;
    if (low == "twenty") return 20;
    if (low == "thirty") return 30;
    if (low.empty() || low.size() > 6 || low.find_first_not_of("0123456789") != std::string::npos) return 0;
    return std::atoll(low.c_str());
}

// Seconds for "<count> <unit>", or 0 when unknown or beyond the limit.
long long parse_duration(const std::string& number, const std::string& unit) {
    std::string u = to_lower(unit);
    if (!u.empty() && u.back() == 's') u.pop_back();
    const long long per = u == "second" ? 1 : u == "minute" ? 60 : u == "hour" ? 3600 : u == "day" ? 86400 : 0;
    const long long n = parse_count(number);
    return n > 0 && n * per <= kMaxDelaySeconds ? n * per : 0;
}

// True when `text` asks for a timer. `seconds` stays 0 if the length is not understood.
bool parse_timer(const std::string& text, long long& seconds, std::string& span) {
    std::string low = to_lower(trim(text));
    while (!low.empty() && (low.back() == '.' || low.back() == '!' || low.back() == '?')) low.pop_back();
    for (const std::string polite : {"can you ", "could you ", "please "}) {
        if (low.compare(0, polite.size(), polite) == 0) low.erase(0, polite.size());
    }
    if (low.rfind("set a timer", 0) != 0 && low.rfind("set timer", 0) != 0) return false;
    std::istringstream words(low.substr(low.find("timer") + 5));
    std::string head, number, unit, extra;
    words >> head >> number >> unit >> extra;
    if (head == "for" && (extra.empty() || extra == "please")) {
        seconds = parse_duration(number, unit);
        span = number + " " + unit;
    }
    return true;
}

// "in 10 minutes to call mum" -> seconds 600, what "call mum". Accepts "a"/"an" for one.
bool parse_remind(const std::string& text, long long& seconds, std::string& what, std::string& span) {
    const std::string low = to_lower(text);
    const std::string head = "remind me in ";
    if (low.compare(0, head.size(), head) != 0) return false;
    std::istringstream words(text.substr(head.size()));
    std::string number, unit, to;
    if (!(words >> number >> unit >> to) || to_lower(to) != "to") return false;
    seconds = parse_duration(number, unit);
    if (seconds == 0) return false;
    std::getline(words, what);
    what = clean(what);
    span = number + " " + unit;
    return !what.empty();
}

// Parses "5pm", "5 pm", "5:30pm", "5:30 pm", "17:30", "09:05".
// Bare numbers without ":MM" or "am"/"pm" are rejected to avoid ambiguity.
bool parse_clock_time(std::istringstream& words, int& hour, int& minute) {
    std::string token;
    if (!(words >> token)) return false;
    std::string low = to_lower(token);
    std::string ampm;
    if (low.size() > 2 && (low.compare(low.size() - 2, 2, "am") == 0 || low.compare(low.size() - 2, 2, "pm") == 0)) {
        ampm = low.substr(low.size() - 2);
        low.resize(low.size() - 2);
    } else {
        // Peek next word for separate "am" or "pm"
        const auto pos = words.tellg();
        std::string next;
        if (words >> next) {
            const std::string lnext = to_lower(next);
            if (lnext == "am" || lnext == "pm") {
                ampm = lnext;
            } else {
                words.clear();
                words.seekg(pos);
            }
        } else {
            words.clear();
            words.seekg(pos);
        }
    }

    const auto colon = low.find(':');
    const bool has_colon = colon != std::string::npos;
    if (!has_colon && ampm.empty()) return false;

    const std::string h_str = has_colon ? low.substr(0, colon) : low;
    const std::string m_str = has_colon ? low.substr(colon + 1) : "00";
    if (h_str.empty() || h_str.size() > 2 || h_str.find_first_not_of("0123456789") != std::string::npos) return false;
    if (m_str.size() != 2 || m_str.find_first_not_of("0123456789") != std::string::npos) return false;

    const int h = std::atoi(h_str.c_str());
    const int m = std::atoi(m_str.c_str());
    if (m < 0 || m > 59) return false;

    if (!ampm.empty()) {
        if (h < 1 || h > 12) return false;
        hour = (ampm == "am") ? (h == 12 ? 0 : h) : (h == 12 ? 12 : h + 12);
    } else {
        if (h < 0 || h > 23) return false;
        hour = h;
    }
    minute = m;
    return true;
}

bool to_local(std::time_t t, std::tm& out) {
#ifdef _WIN32
    return localtime_s(&out, &t) == 0;
#else
    return localtime_r(&t, &out) != nullptr;
#endif
}

bool next_occurrence(std::time_t now, int hour, int minute, std::time_t& out) {
    std::tm local{};
    if (!to_local(now, local)) return false;
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_isdst = -1;
    std::time_t target = std::mktime(&local);
    if (target == static_cast<std::time_t>(-1)) return false;
    if (target <= now) {
        if (!to_local(now, local)) return false;
        local.tm_mday += 1;
        local.tm_hour = hour;
        local.tm_min = minute;
        local.tm_sec = 0;
        local.tm_isdst = -1;
        target = std::mktime(&local);
        if (target == static_cast<std::time_t>(-1) || target <= now) return false;
    }
    out = target;
    return true;
}

// "at 5pm to call mum" -> due = next 17:00 after `now`, what = "call mum".
bool parse_remind_at(std::time_t now, const std::string& text, std::time_t& due, std::string& what,
                     std::string& when_str) {
    const std::string low = to_lower(text);
    const std::string head = "remind me at ";
    if (low.compare(0, head.size(), head) != 0) return false;
    std::istringstream words(text.substr(head.size()));
    int hour = 0, minute = 0;
    if (!parse_clock_time(words, hour, minute)) return false;
    std::string to;
    if (!(words >> to) || to_lower(to) != "to") return false;
    std::getline(words, what);
    what = clean(what);
    if (what.empty()) return false;
    if (!next_occurrence(now, hour, minute, due)) return false;
    char buf[8] = {};
    std::snprintf(buf, sizeof buf, "%02d:%02d", hour, minute);
    when_str = buf;
    return true;
}

} // namespace

bool reminders_intent(const std::string& file, std::time_t now, const std::string& text, std::string& reply) {
    const std::string low = to_lower(trim(text));
    const bool due_poll = text == kDueRemindersUtterance;
    long long seconds = 0;
    std::time_t at_due = 0;
    std::string what, span, when_str;
    const bool add_in = parse_remind(text, seconds, what, span);
    const bool add_at = !add_in && parse_remind_at(now, text, at_due, what, when_str);
    const bool timer = !add_in && !add_at && parse_timer(text, seconds, span);
    if (timer && seconds > 0) what = "your " + span + " timer is up";
    const bool add = add_in || add_at || (timer && seconds > 0);
    const bool list = low == "list reminders" || low == "my reminders" || low == "what are my reminders" ||
                      low == "what reminders do i have";
    if (!due_poll && !add && !list && !timer) return false;
    if (file.empty()) {
        reply = due_poll ? "" : "Reminders are off. Set cipher_reminders_file in cipher.conf.";
        return true;
    }
    // Answered here so the model cannot claim it set a timer.
    if (timer && !add) return reply = "I didn't catch the length. Say: set a timer for 5 minutes.", true;
    std::vector<Entry> entries;
    if (!read_entries(file, entries)) return reply = "I can't read the reminders file.", true;
    if (add) {
        if (entries.size() >= kMaxEntries) return reply = "You have too many reminders waiting.", true;
        const long long due = !add_at ? (static_cast<long long>(now) + seconds) : static_cast<long long>(at_due);
        entries.push_back({due, what});
        if (!write_entries(file, entries)) return reply = "I couldn't save that reminder.", true;
        if (timer) return reply = "OK, timer set for " + span + ".", true;
        reply = add_in ? ("OK, I'll remind you in " + span + " to " + what + ".")
                       : ("OK, I'll remind you at " + when_str + " to " + what + ".");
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
