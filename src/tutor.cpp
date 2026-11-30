#include "cipher/tutor.hpp"

#include <cctype>
#include <cstring>
#include <sstream>

namespace cipher {
namespace {

bool starts_with(const std::string& s, std::size_t pos, const char* prefix) {
    return s.compare(pos, std::strlen(prefix), prefix) == 0;
}

std::string collapse_spaces(const std::string& s) {
    std::string out;
    bool pending = false;
    for (unsigned char c : s) {
        if (std::isspace(c)) {
            pending = !out.empty();
            continue;
        }
        if (pending) out += ' ';
        pending = false;
        out += static_cast<char>(c);
    }
    return out;
}

bool is_markdown_symbol(char c) {
    return std::strchr("*_`#~|[]\\>\r", c) != nullptr;
}

} // namespace

std::string tutor_system_prompt(const std::string& topic, const std::string& level, const std::string& profile) {
    const ServeProfile* found = find_serve_profile(profile);
    std::string p = (found ? found : find_serve_profile("tutor"))->system_prompt;
    if (!level.empty()) p += " Learner level: " + level + ".";
    if (!topic.empty()) p += " Current topic: " + topic + ".";
    return p;
}

bool is_tutor_level(const std::string& level) {
    return level == "beginner" || level == "intermediate" || level == "advanced";
}

std::string sanitize_tutor_reply(const std::string& reply, std::size_t max_bytes) {
    // 1. Remove fenced code blocks (an unterminated fence drops the rest) and URLs.
    std::string t;
    for (std::size_t i = 0; i < reply.size();) {
        if (starts_with(reply, i, "```")) {
            const std::size_t end = reply.find("```", i + 3);
            if (end == std::string::npos) break;
            i = end + 3;
            t += ' ';
        } else if (starts_with(reply, i, "http://") || starts_with(reply, i, "https://") ||
                   starts_with(reply, i, "www.")) {
            while (i < reply.size() && !std::isspace(static_cast<unsigned char>(reply[i]))) ++i;
        } else {
            t += reply[i++];
        }
    }

    // 2. Per line: drop leading list/heading/quote markers, then markdown symbols.
    std::istringstream lines(t);
    std::string line, joined;
    while (std::getline(lines, line)) {
        const std::size_t b = line.find_first_not_of(" \t#>-+*");
        if (b == std::string::npos) continue;
        for (std::size_t i = b; i < line.size(); ++i) {
            if (!is_markdown_symbol(line[i])) joined += line[i];
        }
        joined += ' ';
    }
    const std::string s = collapse_spaces(joined);

    // 3. Cap on a sentence boundary.
    if (s.size() <= max_bytes) return s;
    std::size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut; // never split UTF-8
    const std::string head = s.substr(0, cut);
    const std::size_t stop = head.find_last_of(".!?");
    if (stop != std::string::npos) return head.substr(0, stop + 1);
    const std::size_t space = head.find_last_of(' ');
    return space != std::string::npos ? head.substr(0, space) : head;
}

} // namespace cipher
