#include "cipher/tutor.hpp"

#include <algorithm>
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

// Drops a trailing fragment of at most 4 spaces that ends in ':' with nothing after it, e.g. "Question:".
std::string drop_dangling_label(std::string s) {
    while (!s.empty() && s.back() == ':') {
        const std::size_t stop = s.find_last_of(".!?");
        const std::size_t from = stop == std::string::npos ? 0 : stop + 1;
        const std::string tail = s.substr(from);
        if (std::count(tail.begin(), tail.end(), ' ') > 4) break;
        s.erase(from);
        while (!s.empty() && s.back() == ' ') s.pop_back();
    }
    return s;
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// True for text that reads as source code when spoken: a code-looking start or code-only punctuation.
bool looks_like_code(const std::string& text) {
    const std::string t = lower(text);
    for (const char* p : {"print(", "def ", "import ", "#include"}) {
        if (starts_with(t, 0, p)) return true;
    }
    for (const char* m : {");", "=>"}) {
        if (t.find(m) != std::string::npos) return true;
    }
    return false;
}

// True for a sentence that only announces code, e.g. "Here's a simple Python script:".
bool announces_code(const std::string& text) {
    const std::string t = lower(text);
    if (!starts_with(t, 0, "here's") && !starts_with(t, 0, "here is") && !starts_with(t, 0, "here are")) return false;
    for (const char* w : {"script", "code", "snippet", "program"}) {
        if (t.find(w) != std::string::npos) return true;
    }
    return false;
}

// Drops sentences that are code or announce code. Sentence ends at .!? followed by a space.
std::string drop_code_sentences(const std::string& s) {
    std::string out, cur;
    auto flush = [&]() {
        if (!cur.empty() && !looks_like_code(cur) && !announces_code(cur)) out += (out.empty() ? "" : " ") + cur;
        cur.clear();
    };
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == ' ' && !cur.empty() && std::strchr(".!?", cur.back())) {
            flush();
        } else if (!(s[i] == ' ' && cur.empty())) {
            cur += s[i];
        }
    }
    flush();
    return out;
}

} // namespace

std::string tutor_system_prompt(const std::string& topic, const std::string& level, const std::string& profile) {
    const ServeProfile* found = find_serve_profile(profile);
    const ServeProfile* chosen = found ? found : find_serve_profile("tutor");
    std::string p = chosen->system_prompt;
    if (!chosen->uses_context) return p;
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
        if (looks_like_code(line.substr(line.find_first_not_of(" \t")))) continue;
        for (std::size_t i = b; i < line.size(); ++i) {
            if (!is_markdown_symbol(line[i])) joined += line[i];
        }
        joined += ' ';
    }
    const std::string s = drop_dangling_label(drop_code_sentences(collapse_spaces(joined)));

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
