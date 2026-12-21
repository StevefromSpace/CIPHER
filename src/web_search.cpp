#include "cipher/web_search.hpp"

#include "cipher/text_util.hpp"

#include <nlohmann/json.hpp>

#include <cctype>
#include <cstdlib>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#endif

namespace cipher {
namespace {

constexpr std::size_t kMaxQueryBytes = 200;
constexpr std::size_t kMaxResults = 3;
const char kPlaceholder[] = "{query}";

void append_utf8(std::string& out, unsigned long cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF) {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// Entity at s[i] == '&' -> decoded text, advancing i past it. Unknown entities stay literal.
bool decode_entity(const std::string& s, std::size_t& i, std::string& out) {
    const auto semi = s.find(';', i);
    if (semi == std::string::npos || semi - i > 10) return false;
    const std::string name = s.substr(i + 1, semi - i - 1);
    if (name == "quot") out += '"';
    else if (name == "amp") out += '&';
    else if (name == "apos") out += '\'';
    else if (name == "lt") out += '<';
    else if (name == "gt") out += '>';
    else if (name == "nbsp") out += ' ';
    else if (name.size() > 1 && name[0] == '#') {
        const bool hex = name[1] == 'x' || name[1] == 'X';
        const std::string digits = name.substr(hex ? 2 : 1);
        if (digits.empty() || digits.find_first_not_of(hex ? "0123456789abcdefABCDEF" : "0123456789") != std::string::npos) return false;
        append_utf8(out, std::strtoul(digits.c_str(), nullptr, hex ? 16 : 10));
    } else {
        return false;
    }
    i = semi;
    return true;
}

// Drops <tags>, decodes entities, turns control characters into spaces.
std::string plain_text(const std::string& html) {
    std::string out;
    for (std::size_t i = 0; i < html.size(); ++i) {
        const char c = html[i];
        if (c == '<') {
            const auto close = html.find('>', i);
            if (close == std::string::npos) break;
            i = close;
        } else if (c != '&' || !decode_entity(html, i, out)) {
            out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
        }
    }
    return trim(out);
}

std::string cut_utf8(std::string s, std::size_t cap, const char* tail = "...") {
    if (s.size() <= cap) return s;
    std::size_t cut = cap;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + tail;
}

// Stops at the last sentence end or word boundary before `cap` instead of chopping mid-word.
std::string trim_reply_boundary(const std::string& s, std::size_t cap) {
    if (s.size() <= cap) return s;
    std::size_t cut = cap;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;

    // Prefer the last sentence end (. ! ? followed by whitespace or at cut, or a newline).
    for (std::size_t i = cut; i > 0; --i) {
        const char ch = s[i - 1];
        if (ch == '\n') {
            std::size_t end = i - 1;
            while (end > 0 && s[end - 1] == ' ') --end;
            if (end > 0) return s.substr(0, end);
        }
        if ((ch == '.' || ch == '!' || ch == '?') &&
            (i == s.size() || std::isspace(static_cast<unsigned char>(s[i])))) {
            return s.substr(0, i);
        }
    }

    // Otherwise stop at the last word boundary before `cut` (or at `cut` if already at a boundary).
    if (cut < s.size() && std::isspace(static_cast<unsigned char>(s[cut]))) {
        std::size_t end = cut;
        while (end > 0 && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
        if (end > 0) return s.substr(0, end) + "...";
    }
    for (std::size_t i = cut; i > 0; --i) {
        if (std::isspace(static_cast<unsigned char>(s[i - 1]))) {
            std::size_t end = i - 1;
            while (end > 0 && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
            if (end > 0) return s.substr(0, end) + "...";
            break;
        }
    }
    return s.substr(0, cut) + "...";
}

// Query after "search for|search the web for|look up"; empty when the sentence is not a search.
std::string query_of(const std::string& text) {
    const std::string low = to_lower(text);
    for (const char* p : {"search the web for ", "search for ", "look up "}) {
        const std::string prefix(p);
        if (low.compare(0, prefix.size(), prefix) == 0) return trim(text.substr(prefix.size()));
    }
    return {};
}

} // namespace

std::string url_encode(const std::string& text) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 15];
        }
    }
    return out;
}

bool web_search_intent(const std::string& url_template, const WebFetcher& fetcher, const std::string& text,
                       std::size_t max_reply_bytes, std::string& reply) {
    if (url_template.empty()) return false;
    std::string query = query_of(text);
    if (query.empty()) return false;
    query = cut_utf8(query, kMaxQueryBytes, "");
    for (char& c : query) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    while (!query.empty() && (query.back() == '.' || query.back() == '?' || query.back() == '!')) query.pop_back();
    if (query.empty()) return false;
    std::string url = url_template;
    const auto at = url.find(kPlaceholder);
    if (at == std::string::npos) return reply = "Web search is misconfigured: web_search_url needs {query}.", true;
    url.replace(at, sizeof(kPlaceholder) - 1, url_encode(query));

#ifndef _WIN32
    if (!fetcher) return reply = "Web search isn't supported on this platform yet.", true;
#endif
    std::string body;
    if (!(fetcher ? fetcher : WebFetcher(http_get))(url, body)) return reply = "I couldn't reach the search service.", true;
    const nlohmann::json json = nlohmann::json::parse(body, nullptr, false);
    if (json.is_discarded() || !json.is_object() || !json.contains("query") || !json["query"].is_object() ||
        !json["query"].contains("search") || !json["query"]["search"].is_array()) {
        return reply = "The search service gave an answer I couldn't read.", true;
    }
    std::string lines;
    std::size_t count = 0;
    for (const nlohmann::json& hit : json["query"]["search"]) {
        if (count >= kMaxResults) break;
        if (!hit.is_object() || !hit.contains("title") || !hit["title"].is_string()) continue;
        const std::string title = plain_text(hit["title"].get<std::string>());
        const std::string snippet = hit.contains("snippet") && hit["snippet"].is_string() ? plain_text(hit["snippet"].get<std::string>()) : "";
        if (title.empty()) continue;
        lines += (count++ ? "\n" : "") + title + (snippet.empty() ? "" : ": " + snippet);
    }
    reply = count == 0 ? "I found nothing for that." : trim_reply_boundary(lines, max_reply_bytes);
    return true;
}

#ifdef _WIN32
namespace {

constexpr std::size_t kMaxBodyBytes = 256 * 1024;
constexpr int kTimeoutMs = 8000;

std::wstring widen(const std::string& s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

struct Handle {
    HINTERNET h;
    explicit Handle(HINTERNET handle) : h(handle) {}
    ~Handle() { if (h) WinHttpCloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

} // namespace

bool http_get(const std::string& url, std::string& body) {
    body.clear();
    const std::wstring wide = widen(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof parts;
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (wide.empty() || !WinHttpCrackUrl(wide.c_str(), static_cast<DWORD>(wide.size()), 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS) {
        return false;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring target = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) +
                                std::wstring(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    Handle session(WinHttpOpen(L"CIPHER/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.h || !WinHttpSetTimeouts(session.h, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs)) return false;
    Handle connection(WinHttpConnect(session.h, host.c_str(), parts.nPort, 0));
    if (!connection.h) return false;
    Handle request(WinHttpOpenRequest(connection.h, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.h) return false;
    DWORD no_redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &no_redirect, sizeof no_redirect)) return false;
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr)) {
        return false;
    }
    DWORD status = 0, status_size = sizeof status;
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                             &status, &status_size, WINHTTP_NO_HEADER_INDEX) || status != 200) {
        return false;
    }
    for (;;) {
        char chunk[4096];
        DWORD got = 0;
        if (!WinHttpReadData(request.h, chunk, sizeof chunk, &got)) return false;
        if (got == 0) return true;
        if (body.size() + got > kMaxBodyBytes) return false; // too big to be a search answer
        body.append(chunk, got);
    }
}
#else
// shortcut: no HTTPS client off Windows (needs libcurl or OpenSSL, which CIPHER does not add); upgrade when a POSIX build needs web search.
bool http_get(const std::string&, std::string&) { return false; }
#endif

} // namespace cipher
