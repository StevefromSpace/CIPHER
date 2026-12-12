#ifndef CIPHER_ORCHESTRATION_CONTENT_GUARD_HPP
#define CIPHER_ORCHESTRATION_CONTENT_GUARD_HPP

// Shared by the implementation executor (before commit) and the pipeline (before push and in review), so a model
// cannot get a credential or a governance file onto origin. Plain substring/char-class scans, linear time: std::regex
// on MSVC is far too slow for large diffs.

#include <algorithm>
#include <cctype>
#include <string>

namespace cipher::orchestration {

namespace secret_scan_detail {

inline bool starts_with(const std::string& text, const char* prefix) { return text.rfind(prefix, 0) == 0; }

inline bool is_alnum(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }
inline bool is_token_char(char c) { return is_alnum(c) || c == '_'; }
inline bool is_token_dash_char(char c) { return is_token_char(c) || c == '-'; }

// Length of the run of chars accepted by `accept` starting at `pos`.
template <typename Accept>
std::size_t run_length(const std::string& text, std::size_t pos, Accept accept) {
    std::size_t end = pos;
    while (end < text.size() && accept(text[end])) ++end;
    return end - pos;
}

// True when `prefix` is followed by at least `min_run` accepted chars. After a miss the scan resumes past the run,
// so the whole pass stays linear. `standalone` also requires a non-alphanumeric char before the prefix ("task-" vs "sk-").
template <typename Accept>
bool prefix_then_run(const std::string& text, const char* prefix, std::size_t min_run, Accept accept, bool standalone = false) {
    const std::string needle = prefix;
    for (std::size_t at = text.find(needle); at != std::string::npos;) {
        const std::size_t body = at + needle.size();
        const std::size_t length = run_length(text, body, accept);
        if (length >= min_run && !(standalone && at > 0 && is_alnum(text[at - 1]))) return true;
        at = text.find(needle, body + length);
    }
    return false;
}

// JWT: eyJ<10+>.<10+>.
inline bool has_jwt(const std::string& text) {
    for (std::size_t at = text.find("eyJ"); at != std::string::npos;) {
        const std::size_t body = at + 3;
        const std::size_t first = run_length(text, body, is_token_dash_char);
        std::size_t next = body + first;
        if (first >= 10 && next < text.size() && text[next] == '.') {
            const std::size_t second = run_length(text, next + 1, is_token_dash_char);
            if (second >= 10 && next + 1 + second < text.size() && text[next + 1 + second] == '.') return true;
        }
        at = text.find("eyJ", next);
    }
    return false;
}

}  // namespace secret_scan_detail

// Paths an implementation job must never touch without the owner: governance, CI, pipeline tooling, dependencies,
// secrets. Case-insensitive (Windows). Expects a repo-relative path with '/' separators.
inline bool is_protected_path(const std::string& path) {
    using secret_scan_detail::starts_with;
    std::string p = path;
    std::transform(p.begin(), p.end(), p.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return starts_with(p, "tools/pipeline/") || starts_with(p, ".github/") || starts_with(p, "third_party/") ||
           starts_with(p, ".claude/") || p == "agents.md" || p == "docs/agent_role_contract.md" ||
           p == "cmakelists.txt" || p.find(".env") != std::string::npos || p.find("secret") != std::string::npos ||
           p.find("credential") != std::string::npos;
}

// True when `text` (a diff or file content) contains something shaped like a credential.
inline bool has_secret_marker(const std::string& text) {
    using namespace secret_scan_detail;
    // Fixed markers: PEM private keys of every kind (OPENSSH, RSA, EC, ...), legacy prefixes, AWS key ids, Slack tokens.
    for (const char* marker : {"PRIVATE KEY-----", "BEGIN PRIVATE KEY", "BEGIN RSA PRIVATE KEY", "ghp_", "github_pat_",
                               "sk-ant-", "AKIA", "xoxb-", "xoxa-", "xoxp-", "xoxr-", "xoxs-"})
        if (text.find(marker) != std::string::npos) return true;
    for (const char* prefix : {"gho_", "ghu_", "ghs_", "ghr_"})
        if (prefix_then_run(text, prefix, 20, is_alnum)) return true;
    return prefix_then_run(text, "sk-", 20, is_token_dash_char, true) || has_jwt(text);
}

}  // namespace cipher::orchestration

#endif  // CIPHER_ORCHESTRATION_CONTENT_GUARD_HPP
