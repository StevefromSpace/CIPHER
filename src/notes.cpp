#include "cipher/notes.hpp"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <regex>
#include <system_error>

namespace cipher {

namespace fs = std::filesystem;

std::string redact_secrets(const std::string& text) {
    static const std::regex block(R"(-----BEGIN [A-Z ]*PRIVATE KEY-----[\s\S]*?-----END [A-Z ]*PRIVATE KEY-----)");
    static const std::regex token(R"((ghp_|gho_|github_pat_|sk-ant-|sk-|xox[bap]-|AKIA)[A-Za-z0-9_\-]{8,})");
    static const std::regex pair(R"(((?:password|passwd|secret|token|api[_-]?key)\s*[=:]\s*)[^\s,;]+)",
                                 std::regex::icase);
    std::string out = std::regex_replace(text, block, "[REDACTED]");
    out = std::regex_replace(out, token, "[REDACTED]");
    return std::regex_replace(out, pair, "$1[REDACTED]");
}

std::string note_slug(const std::string& text) {
    std::string slug;
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        const bool keep = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (keep) slug += c;
        else if (!slug.empty() && slug.back() != '-') slug += '-';
        if (slug.size() >= 40) break;
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug.empty() ? "note" : slug;
}

namespace {

std::string timestamp(const char* format) {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm parts{};
#if defined(_WIN32)
    localtime_s(&parts, &now);
#else
    localtime_r(&now, &parts);
#endif
    char buffer[40];
    std::strftime(buffer, sizeof buffer, format, &parts);
    return buffer;
}

// True when `path` is a direct child of `dir`.
bool is_direct_child(const fs::path& dir, const fs::path& path) {
    return path.lexically_normal().parent_path() == dir.lexically_normal();
}

}  // namespace

NoteResult NotesExporter::write(const std::string& source, const std::vector<std::string>& tags,
                                const std::string& title, const std::string& body) const {
    NoteResult result;
    if (!enabled()) {
        result.error = "notes are off: set notes_dir in cipher.conf";
        return result;
    }
    std::error_code ec;
    fs::create_directories(directory_, ec);
    const fs::path dir = fs::weakly_canonical(fs::absolute(directory_), ec);
    if (ec || !fs::is_directory(dir)) {
        result.error = "notes_dir is not a usable folder";
        return result;
    }

    // Cap before redacting: std::regex is very slow on large inputs (MSVC spun for minutes on 128 KiB).
    const bool truncated = body.size() > kMaxNoteBytes;
    std::string text = redact_secrets(truncated ? body.substr(0, kMaxNoteBytes) : body);
    if (truncated) text += "\n\n[truncated at size cap]\n";

    std::string tag_list;
    for (const std::string& tag : tags) tag_list += (tag_list.empty() ? "" : ", ") + note_slug(tag);
    const std::string content = "---\ndate: " + timestamp("%Y-%m-%dT%H:%M:%S") + "\nsource: " + note_slug(source) +
                                "\ntags: [" + tag_list + "]\n---\n\n" + text +
                                (text.empty() || text.back() != '\n' ? "\n" : "");

    const std::string stem = note_slug(title) + "-" + timestamp("%Y%m%d-%H%M%S");
    fs::path target = dir / (stem + ".md");
    // shortcut: exists-then-rename is not race-free across processes; fine for one REPL writer.
    for (int n = 2; fs::exists(target); ++n) target = dir / (stem + "-" + std::to_string(n) + ".md");
    if (!is_direct_child(dir, target)) {
        result.error = "note path escapes notes_dir";
        return result;
    }

    const fs::path temp = target.string() + ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << content;
        out.flush();
        if (!out) {
            fs::remove(temp, ec);
            result.error = "could not write note";
            return result;
        }
    }
    fs::rename(temp, target, ec);
    if (ec) {
        fs::remove(temp, ec);
        result.error = "could not finalize note";
        return result;
    }
    result.ok = true;
    result.path = target.string();
    return result;
}

bool handle_note_command(const NotesExporter& notes, const std::string& input, std::string& reply) {
    if (input != "note" && input.rfind("note ", 0) != 0) return false;
    const std::size_t start = input.find_first_not_of(" \t", 4);
    if (start == std::string::npos) {
        reply = "usage: note <text>";
        return true;
    }
    const std::string text = input.substr(start);
    const NoteResult result = notes.write("repl", {"note"}, text.substr(0, 60), text);
    reply = result.ok ? "note saved: " + result.path : "note not saved: " + result.error;
    return true;
}

}  // namespace cipher
