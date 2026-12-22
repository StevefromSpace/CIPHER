#include "cipher/calendar.hpp"

#include "cipher/filesystem_tools.hpp"
#include "cipher/notes.hpp"
#include "cipher/text_util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <vector>

namespace cipher {
namespace {

namespace fs = std::filesystem;

constexpr std::uintmax_t kMaxCalendarBytes = 1024 * 1024; // 1 MiB cap for local .ics files

struct CalendarEvent {
    std::string summary;
    std::time_t start = 0;
    std::time_t end = 0;
    bool has_end = false;
    bool all_day = false;
    int start_year = 0, start_mon = 0, start_mday = 0;
    int start_hour = 0, start_min = 0;
};

enum class QueryKind { None, Today, Tomorrow, Next };

std::string trim_copy(const std::string& s, const char* chars = " \t\r\n.?!,:") {
    const auto first = s.find_first_not_of(chars);
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(chars) - first + 1);
}

std::string speakable_cap(std::string s, std::size_t cap) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    if (s.size() <= cap) return s;
    std::size_t cut = cap;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + "...";
}

bool to_local_tm(std::time_t t, std::tm& out) {
#ifdef _WIN32
    return localtime_s(&out, &t) == 0;
#else
    return localtime_r(&t, &out) != nullptr;
#endif
}

std::time_t utc_tm_to_time_t(std::tm& tm_val) {
#ifdef _WIN32
    return _mkgmtime(&tm_val);
#else
    return timegm(&tm_val);
#endif
}

QueryKind classify_query(const std::string& utterance) {
    const std::string low = to_lower(trim_copy(utterance));
    for (const char* q : {"what's on my calendar tomorrow", "what is on my calendar tomorrow",
                          "tomorrow's calendar", "my calendar tomorrow", "my schedule tomorrow",
                          "what's my schedule tomorrow", "what is my schedule tomorrow",
                          "what's on tomorrow", "what is on tomorrow"}) {
        if (low == q) return QueryKind::Tomorrow;
    }
    for (const char* q : {"what's on my calendar today", "what is on my calendar today",
                          "what's on my calendar", "what is on my calendar", "today's calendar",
                          "my calendar today", "my schedule today", "what's my schedule today",
                          "what is my schedule today", "what's my schedule", "what is my schedule",
                          "what's on today", "what is on today"}) {
        if (low == q) return QueryKind::Today;
    }
    for (const char* q : {"what's my next event", "what is my next event", "next event",
                          "what's my next meeting", "what is my next meeting", "next meeting"}) {
        if (low == q) return QueryKind::Next;
    }
    return QueryKind::None;
}

std::string unescape_ics_text(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            const char nxt = raw[i + 1];
            if (nxt == 'n' || nxt == 'N') {
                out.push_back(' ');
                ++i;
                continue;
            }
            if (nxt == ',' || nxt == ';' || nxt == '\\') {
                out.push_back(nxt);
                ++i;
                continue;
            }
        }
        out.push_back(raw[i]);
    }
    return trim_copy(out, " \t\r\n");
}

bool parse_digits(const std::string& s, std::size_t pos, std::size_t len, int& out) {
    if (pos + len > s.size()) return false;
    int val = 0;
    for (std::size_t i = 0; i < len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(s[pos + i]);
        if (!std::isdigit(ch)) return false;
        val = val * 10 + (ch - '0');
    }
    out = val;
    return true;
}

bool parse_ics_datetime(const std::string& raw, std::time_t& out_time, bool& out_all_day,
                        std::tm& out_local) {
    const std::string val = trim_copy(raw, " \t\r\n");
    int year = 0, mon = 0, mday = 0;
    if (!parse_digits(val, 0, 4, year) || !parse_digits(val, 4, 2, mon) ||
        !parse_digits(val, 6, 2, mday)) {
        return false;
    }
    if (mon < 1 || mon > 12 || mday < 1 || mday > 31) return false;

    if (val.size() == 8) {
        std::tm local{};
        local.tm_year = year - 1900;
        local.tm_mon = mon - 1;
        local.tm_mday = mday;
        local.tm_isdst = -1;
        const std::time_t t = std::mktime(&local);
        if (t == static_cast<std::time_t>(-1)) return false;
        out_time = t;
        out_all_day = true;
        out_local = local;
        return true;
    }

    if (val.size() < 15 || val[8] != 'T') return false;
    int hour = 0, min = 0, sec = 0;
    if (!parse_digits(val, 9, 2, hour) || !parse_digits(val, 11, 2, min) ||
        !parse_digits(val, 13, 2, sec)) {
        return false;
    }
    if (hour > 23 || min > 59 || sec > 60) return false;

    const bool is_utc = val.size() >= 16 && (val[15] == 'Z' || val[15] == 'z');
    std::tm tm_val{};
    tm_val.tm_year = year - 1900;
    tm_val.tm_mon = mon - 1;
    tm_val.tm_mday = mday;
    tm_val.tm_hour = hour;
    tm_val.tm_min = min;
    tm_val.tm_sec = sec;

    if (is_utc) {
        tm_val.tm_isdst = 0;
        const std::time_t t = utc_tm_to_time_t(tm_val);
        if (t == static_cast<std::time_t>(-1) || !to_local_tm(t, out_local)) return false;
        out_time = t;
    } else {
        tm_val.tm_isdst = -1;
        const std::time_t t = std::mktime(&tm_val);
        if (t == static_cast<std::time_t>(-1)) return false;
        out_time = t;
        out_local = tm_val;
    }
    out_all_day = false;
    return true;
}

std::vector<std::string> unfold_ics_lines(const std::string& content) {
    std::vector<std::string> lines;
    std::istringstream stream(content);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && (line[0] == ' ' || line[0] == '\t') && !lines.empty()) {
            lines.back().append(line.substr(1));
        } else {
            lines.push_back(std::move(line));
        }
    }
    return lines;
}

std::vector<CalendarEvent> parse_ics_events(const std::string& content) {
    std::vector<CalendarEvent> events;
    bool in_event = false;
    CalendarEvent current{};
    bool has_start = false;

    for (const std::string& line : unfold_ics_lines(content)) {
        const std::string up = to_lower(line);
        if (up == "begin:vevent") {
            in_event = true;
            current = CalendarEvent{};
            has_start = false;
            continue;
        }
        if (up == "end:vevent") {
            if (in_event && has_start && !current.summary.empty()) {
                events.push_back(std::move(current));
            }
            in_event = false;
            continue;
        }
        if (!in_event) continue;

        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string prop = to_lower(line.substr(0, colon));
        const auto semi = prop.find(';');
        if (semi != std::string::npos) prop.resize(semi);
        const std::string value = line.substr(colon + 1);

        if (prop == "summary") {
            current.summary = unescape_ics_text(value);
        } else if (prop == "dtstart") {
            std::tm local{};
            if (parse_ics_datetime(value, current.start, current.all_day, local)) {
                current.start_year = local.tm_year;
                current.start_mon = local.tm_mon;
                current.start_mday = local.tm_mday;
                current.start_hour = local.tm_hour;
                current.start_min = local.tm_min;
                has_start = true;
            }
        } else if (prop == "dtend") {
            std::tm local{};
            bool end_all_day = false;
            if (parse_ics_datetime(value, current.end, end_all_day, local)) {
                current.has_end = true;
            }
        }
    }
    return events;
}

bool read_ics_file(const std::string& path_str, std::string& content) {
    std::error_code ec;
    const fs::path p(path_str);
    if (fs::is_symlink(p, ec) || ec) return false;
    if (!fs::is_regular_file(p, ec) || ec) return false;
    const auto sz = fs::file_size(p, ec);
    if (ec || sz > kMaxCalendarBytes) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    content.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}

std::string format_event(const CalendarEvent& ev, bool include_date) {
    const std::string safe_summary = redact_secrets(ev.summary);
    char buf[32] = {};
    if (include_date) {
        if (ev.all_day) {
            std::snprintf(buf, sizeof buf, "%04d-%02d-%02d (all day) ", ev.start_year + 1900,
                          ev.start_mon + 1, ev.start_mday);
        } else {
            std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d ", ev.start_year + 1900,
                          ev.start_mon + 1, ev.start_mday, ev.start_hour, ev.start_min);
        }
        return std::string(buf) + safe_summary;
    }
    if (ev.all_day) return "all day: " + safe_summary;
    std::snprintf(buf, sizeof buf, "%02d:%02d ", ev.start_hour, ev.start_min);
    return std::string(buf) + safe_summary;
}

} // namespace

bool calendar_intent(const std::string& calendar_file, std::time_t now, const std::string& utterance,
                     std::size_t max_reply_bytes, std::string& reply) {
    const QueryKind kind = classify_query(utterance);
    if (kind == QueryKind::None) return false;

    if (calendar_file.empty()) {
        reply = "Calendar is off. Set cipher_calendar_file in cipher.conf.";
        return true;
    }

    std::string raw;
    if (!read_ics_file(calendar_file, raw)) {
        reply = "I couldn't read the calendar file.";
        return true;
    }

    const std::vector<CalendarEvent> all = parse_ics_events(raw);
    std::tm target_tm{};
    if (!to_local_tm(now, target_tm)) {
        reply = "I couldn't check the calendar time.";
        return true;
    }

    if (kind == QueryKind::Next) {
        std::vector<const CalendarEvent*> upcoming;
        for (const auto& ev : all) {
            if (ev.start >= now) upcoming.push_back(&ev);
        }
        if (upcoming.empty()) {
            reply = "You have no upcoming events.";
            return true;
        }
        std::sort(upcoming.begin(), upcoming.end(), [](const CalendarEvent* a, const CalendarEvent* b) {
            return a->start < b->start;
        });
        reply = speakable_cap("Next event: " + format_event(*upcoming.front(), true) + ".",
                              max_reply_bytes);
        return true;
    }

    const bool tomorrow = (kind == QueryKind::Tomorrow);
    if (tomorrow) {
        target_tm.tm_mday += 1;
        target_tm.tm_isdst = -1;
        if (std::mktime(&target_tm) == static_cast<std::time_t>(-1)) {
            reply = "I couldn't check the calendar time.";
            return true;
        }
    }

    std::tm day_start_tm = target_tm;
    day_start_tm.tm_hour = 0;
    day_start_tm.tm_min = 0;
    day_start_tm.tm_sec = 0;
    day_start_tm.tm_isdst = -1;
    const std::time_t day_start = std::mktime(&day_start_tm);

    std::tm day_end_tm = day_start_tm;
    day_end_tm.tm_mday += 1;
    day_end_tm.tm_isdst = -1;
    const std::time_t day_end = std::mktime(&day_end_tm);

    std::vector<const CalendarEvent*> matches;
    for (const auto& ev : all) {
        const bool starts_on_day = (ev.start_year == target_tm.tm_year &&
                                    ev.start_mon == target_tm.tm_mon &&
                                    ev.start_mday == target_tm.tm_mday);
        const bool spans_day = ev.has_end && ev.start < day_end && ev.end > day_start;
        if (starts_on_day || spans_day) matches.push_back(&ev);
    }

    if (matches.empty()) {
        reply = tomorrow ? "You have nothing on your calendar tomorrow."
                         : "You have nothing on your calendar today.";
        return true;
    }

    std::sort(matches.begin(), matches.end(), [](const CalendarEvent* a, const CalendarEvent* b) {
        if (a->all_day != b->all_day) return a->all_day > b->all_day;
        return a->start < b->start;
    });

    std::string out = tomorrow ? "Tomorrow's calendar: " : "Today's calendar: ";
    for (std::size_t i = 0; i < matches.size(); ++i) {
        if (i > 0) out += "; ";
        out += format_event(*matches[i], false);
    }
    out += ".";
    reply = speakable_cap(std::move(out), max_reply_bytes);
    return true;
}

} // namespace cipher
