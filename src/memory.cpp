// ---------------------------------------------------------------------------
// src/memory.cpp  —  Persistent Memory Subsystem Implementation
// ---------------------------------------------------------------------------

#include "cipher/memory.hpp"
#include "cipher/text_util.hpp"

#include "cipher/atomic_file.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <unordered_set>
#include <cctype>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace cipher {


namespace {

// Trim leading and trailing ASCII whitespace
// Current Unix epoch seconds
int64_t current_timestamp() noexcept {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
}

// Check if string consists purely of digits (optional leading sign)
bool is_integer(const std::string& s) {
    if (s.empty()) return false;
    size_t start = 0;
    if (s[0] == '-' || s[0] == '+') {
        if (s.size() == 1) return false;
        start = 1;
    }
    for (size_t i = start; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
            return false;
        }
    }
    return true;
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

bool MemoryStore::is_valid_id(const std::string& id) noexcept {
    if (id.empty()) return false;
    for (char c : id) {
        if (!std::isalnum(static_cast<unsigned char>(c)) &&
            c != '_' && c != '-' && c != '.') {
            return false;
        }
    }
    return true;
}

bool MemoryStore::is_valid_category(const std::string& category) noexcept {
    if (category.empty()) return true; // defaults to "general"
    if (category.front() == ' ' || category.back() == ' ') return false;
    for (char c : category) {
        if (c == '\n' || c == '\r' || c == '\t' || static_cast<unsigned char>(c) < 32) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// In-Memory Inspection and Manipulation
// ---------------------------------------------------------------------------

std::optional<size_t> MemoryStore::find_index(const std::string& id) const noexcept {
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].id == id) {
            return i;
        }
    }
    return std::nullopt;
}

bool MemoryStore::has(const std::string& id) const noexcept {
    return find_index(id).has_value();
}

std::optional<MemoryEntry> MemoryStore::get(const std::string& id) const {
    auto idx = find_index(id);
    if (idx) {
        return entries_[*idx];
    }
    return std::nullopt;
}

void MemoryStore::clear() noexcept {
    entries_.clear();
    schema_version_ = CURRENT_SCHEMA_VERSION;
}

// Another entry (different id) with the same category and content.
const MemoryEntry* MemoryStore::find_duplicate(const MemoryEntry& entry) const noexcept {
    for (const auto& e : entries_) {
        if (e.id != entry.id && e.category == entry.category && e.content == entry.content) return &e;
    }
    return nullptr;
}

bool MemoryStore::set(const MemoryEntry& entry, std::string* error_msg) {
    if (!is_valid_id(entry.id)) {
        if (error_msg) {
            *error_msg = "Invalid memory entry ID '" + entry.id +
                         "': IDs must be non-empty and contain only alphanumeric, '_', '-', or '.' characters.";
        }
        return false;
    }

    if (!is_valid_category(entry.category)) {
        if (error_msg) {
            *error_msg = "Invalid memory category '" + entry.category +
                         "': categories must not contain control characters or leading/trailing whitespace.";
        }
        return false;
    }

    if (entry.content.size() > MAX_CONTENT_BYTES) {
        if (error_msg) {
            *error_msg = "Memory entry content is " + std::to_string(entry.content.size()) +
                         " bytes; the limit is " + std::to_string(MAX_CONTENT_BYTES) + " bytes.";
        }
        return false;
    }

    int64_t now = current_timestamp();
    auto idx = find_index(entry.id);

    MemoryEntry sanitized = entry;
    if (sanitized.category.empty()) {
        sanitized.category = "general";
    }

    if (idx) {
        // Update existing entry
        sanitized.created_at = (entry.created_at > 0) ? entry.created_at : entries_[*idx].created_at;
        sanitized.updated_at = (entry.updated_at > 0) ? entry.updated_at : now;
        if (entries_[*idx].category == sanitized.category && entries_[*idx].content == sanitized.content) {
            return true;  // identical re-set: keep timestamps
        }
        if (const MemoryEntry* dup = find_duplicate(sanitized)) {
            if (error_msg) *error_msg = "Duplicate of existing memory entry '" + dup->id + "'.";
            return false;
        }
        entries_[*idx] = sanitized;
    } else {
        // Fail closed: no eviction, so no entry is silently lost.
        if (entries_.size() >= max_entries_) {
            if (error_msg) *error_msg = "Memory is full (" + std::to_string(max_entries_) + " entries); forget one first.";
            return false;
        }
        if (const MemoryEntry* dup = find_duplicate(sanitized)) {
            if (error_msg) *error_msg = "Duplicate of existing memory entry '" + dup->id + "'.";
            return false;
        }
        // Create new entry
        if (sanitized.created_at <= 0) sanitized.created_at = now;
        if (sanitized.updated_at <= 0) sanitized.updated_at = sanitized.created_at;
        entries_.push_back(sanitized);
    }

    return true;
}

bool MemoryStore::set(const std::string& id,
                      const std::string& content,
                      const std::string& category,
                      std::string* error_msg) {
    MemoryEntry entry;
    entry.id = id;
    entry.content = content;
    entry.category = category.empty() ? "general" : category;
    return set(entry, error_msg);
}

bool MemoryStore::remove(const std::string& id) {
    auto idx = find_index(id);
    if (!idx) {
        return false;
    }
    entries_.erase(entries_.begin() + *idx);
    return true;
}

// ---------------------------------------------------------------------------
// Escaping Helpers
// ---------------------------------------------------------------------------

std::string MemoryStore::escape_content(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    for (char c : input) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:   out += c;      break;
        }
    }
    return out;
}

std::string MemoryStore::unescape_content(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\\' && i + 1 < input.size()) {
            char next = input[i + 1];
            switch (next) {
                case '\\': out += '\\'; ++i; break;
                case 'n':  out += '\n'; ++i; break;
                case 'r':  out += '\r'; ++i; break;
                case 't':  out += '\t'; ++i; break;
                default:
                    // Unknown escape sequence, preserve literally
                    out += '\\';
                    out += next;
                    ++i;
                    break;
            }
        } else {
            out += input[i];
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Serialization
// ---------------------------------------------------------------------------

std::string MemoryStore::serialize() const {
    std::ostringstream ss;
    ss << "# CIPHER Persistent Memory Store\n";
    ss << "# Format: cipher-memory-v1\n";
    ss << "schema_version = " << CURRENT_SCHEMA_VERSION << "\n";
    ss << "entry_count = " << entries_.size() << "\n\n";

    for (const auto& entry : entries_) {
        ss << "[entry:" << entry.id << "]\n";
        ss << "category = " << entry.category << "\n";
        ss << "created_at = " << entry.created_at << "\n";
        ss << "updated_at = " << entry.updated_at << "\n";
        ss << "content = " << escape_content(entry.content) << "\n\n";
    }

    return ss.str();
}

// ---------------------------------------------------------------------------
// Parsing and Schema Migration
// ---------------------------------------------------------------------------

namespace {

// Parser state for MemoryStore::load_from_string; errors carry the current line number.
struct LoadState {
    MemoryResult& result;
    int line_number = 0;
    int parsed_schema = -1;
    bool has_schema_header = false;
    int expected_entry_count = -1;
    std::vector<MemoryEntry> entries;
    std::optional<MemoryEntry> current_entry;
    std::unordered_set<std::string> seen_ids;

    void error(const std::string& message) { result.errors.push_back({line_number, message}); }
};

// Strip only the single space separator after '=', preserving the rest of the content.
std::string strip_separator(std::string raw_val) {
    if (!raw_val.empty() && raw_val.front() == ' ') {
        raw_val.erase(0, 1);
    }
    return raw_val;
}

void parse_section_header(LoadState& s, const std::string& trimmed) {
    const std::string section_name = trimmed.substr(1, trimmed.size() - 2);
    if (s.current_entry) {
        s.entries.push_back(*s.current_entry);
        s.current_entry.reset();
    }
    const std::string prefix = "entry:";
    if (section_name.rfind(prefix, 0) != 0) {
        s.error("Unknown section header '[" + section_name + "]'.");
        return;
    }
    const std::string entry_id = section_name.substr(prefix.size());
    if (!MemoryStore::is_valid_id(entry_id)) {
        s.error("Invalid entry section identifier '" + entry_id + "'.");
        return;
    }
    if (s.seen_ids.count(entry_id)) {
        s.error("Duplicate memory entry ID '" + entry_id + "'.");
        return;
    }
    s.seen_ids.insert(entry_id);
    s.current_entry = MemoryEntry{};
    s.current_entry->id = entry_id;
    s.current_entry->category = "general";
}

void parse_timestamp(LoadState& s, const std::string& key, const std::string& val, int64_t& out) {
    if (!is_integer(val)) {
        s.error("Invalid " + key + " timestamp '" + val + "': must be an integer.");
        return;
    }
    try {
        out = std::stoll(val);
    } catch (...) {
        s.error("Timestamp out of range '" + val + "'.");
    }
}

void parse_entry_attribute(LoadState& s, const std::string& key, const std::string& raw_val) {
    MemoryEntry& entry = *s.current_entry;
    if (key == "content") {
        entry.content = MemoryStore::unescape_content(strip_separator(raw_val));
        return;
    }
    const std::string val = trim(raw_val);
    if (key == "category") {
        if (!MemoryStore::is_valid_category(val)) {
            s.error("Invalid category '" + val + "': must not contain control characters or leading/trailing whitespace.");
        } else {
            entry.category = val.empty() ? "general" : val;
        }
    } else if (key == "created_at") {
        parse_timestamp(s, key, val, entry.created_at);
    } else if (key == "updated_at") {
        parse_timestamp(s, key, val, entry.updated_at);
    } else {
        s.error("Unknown entry attribute '" + key + "'.");
    }
}

void parse_schema_version(LoadState& s, const std::string& val) {
    if (!is_integer(val)) {
        s.error("Invalid schema_version value '" + val + "': must be an integer.");
        return;
    }
    try {
        s.parsed_schema = std::stoi(val);
        s.has_schema_header = true;
        if (s.parsed_schema < 0 || s.parsed_schema > MemoryStore::CURRENT_SCHEMA_VERSION) {
            s.error("Unsupported schema version " + val + ". Supported versions: 0, " +
                    std::to_string(MemoryStore::CURRENT_SCHEMA_VERSION) + ".");
        }
    } catch (...) {
        s.error("Schema version out of range: '" + val + "'.");
    }
}

void parse_entry_count(LoadState& s, const std::string& val) {
    if (!is_integer(val)) {
        s.error("Invalid entry_count value '" + val + "'.");
        return;
    }
    try {
        s.expected_entry_count = std::stoi(val);
        if (s.expected_entry_count < 0) {
            s.error("Invalid entry_count value '" + val + "': must not be negative.");
        }
    } catch (...) {
        s.error("Entry count out of range: '" + val + "'.");
    }
}

// Legacy v0 format: flat `id = content` records without [entry:...] sections.
void parse_legacy_entry(LoadState& s, const std::string& key, const std::string& raw_val) {
    if (!MemoryStore::is_valid_id(key)) {
        s.error("Legacy entry ID '" + key + "' is invalid.");
        return;
    }
    if (s.seen_ids.count(key)) {
        s.error("Duplicate legacy entry ID '" + key + "'.");
        return;
    }
    s.seen_ids.insert(key);
    MemoryEntry leg;
    leg.id = key;
    leg.category = "general";
    leg.content = MemoryStore::unescape_content(strip_separator(raw_val));
    const int64_t now = current_timestamp();
    leg.created_at = now;
    leg.updated_at = now;
    s.entries.push_back(leg);
}

void parse_top_level(LoadState& s, const std::string& key, const std::string& raw_val) {
    const std::string val = trim(raw_val);
    if (key == "schema_version") {
        parse_schema_version(s, val);
        return;
    }
    if (key == "entry_count") {
        parse_entry_count(s, val);
        return;
    }
    if (!s.has_schema_header) {
        s.parsed_schema = MemoryStore::LEGACY_SCHEMA_VERSION;
    }
    if (s.parsed_schema == MemoryStore::LEGACY_SCHEMA_VERSION) {
        parse_legacy_entry(s, key, raw_val);
    } else {
        s.error("Unknown top-level property '" + key + "'.");
    }
}

// One non-blank, non-comment line: a section header or a key = value pair.
void parse_line(LoadState& s, const std::string& line, const std::string& trimmed) {
    if (trimmed.front() == '[' && trimmed.back() == ']') {
        parse_section_header(s, trimmed);
        return;
    }
    const auto eq_pos = line.find('=');
    if (eq_pos == std::string::npos) {
        s.error("Syntax error: Expected 'key = value' or '[section]'.");
        return;
    }
    const std::string key = trim(line.substr(0, eq_pos));
    const std::string raw_val = line.substr(eq_pos + 1);
    if (key.empty()) {
        s.error("Syntax error: Missing key before '='.");
        return;
    }
    if (s.current_entry) {
        parse_entry_attribute(s, key, raw_val);
    } else {
        parse_top_level(s, key, raw_val);
    }
}

} // namespace

MemoryResult MemoryStore::load_from_string(const std::string& text) {
    MemoryResult result;
    LoadState s{result};
    std::istringstream ss(text);
    std::string line;
    bool over_cap = false;
    bool has_any_content = false;

    while (std::getline(ss, line)) {
        // Stop early: a file past the entry cap is rejected anyway, so don't parse the rest.
        if (s.seen_ids.size() > max_entries_) {
            over_cap = true;
            break;
        }
        ++s.line_number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::string trimmed = trim(line);
        if (trimmed.empty() || trimmed[0] == '#') {
            continue;
        }
        has_any_content = true;
        parse_line(s, line, trimmed);
    }

    if (s.current_entry) {
        s.entries.push_back(*s.current_entry);
    }

    if (!over_cap && s.expected_entry_count >= 0 && static_cast<int>(s.entries.size()) != s.expected_entry_count) {
        s.error("Mismatched entry count: header specifies " + std::to_string(s.expected_entry_count) +
                " entries, but " + std::to_string(s.entries.size()) + " were parsed.");
    }

    // A completely empty file is a valid, clean empty store.
    if (!has_any_content) {
        clear();
        result.ok = true;
        return result;
    }

    if (result.errors.empty() && (over_cap || s.entries.size() > max_entries_)) {
        result.errors.push_back({0, "Memory file has more than " + std::to_string(max_entries_) +
                                 " entries, over the limit of " + std::to_string(max_entries_) + "."});
    }

    if (!result.errors.empty()) {
        result.ok = false;
        return result;
    }

    // Legacy schema 0 migrates to the current schema on load.
    if (s.parsed_schema == LEGACY_SCHEMA_VERSION) {
        schema_version_ = CURRENT_SCHEMA_VERSION;
    } else {
        schema_version_ = (s.parsed_schema != -1) ? s.parsed_schema : CURRENT_SCHEMA_VERSION;
    }

    entries_ = std::move(s.entries);
    result.ok = true;
    return result;
}

// ---------------------------------------------------------------------------
// File I/O with Atomic Recoverable Write
// ---------------------------------------------------------------------------

MemoryResult MemoryStore::load(const std::string& filepath) {
    MemoryResult result;
    std::error_code ec;

    const bool file_exists = std::filesystem::exists(filepath, ec);
    if (ec) {
        // Inspection failed: existence is unknown, so never reset the store to empty
        result.errors.push_back({0, "Failed to inspect memory file: " + filepath + " (" + ec.message() + ")"});
        result.ok = false;
        return result;
    }

    if (!file_exists) {
        // Missing storage file is not an error — initialize clean empty store
        clear();
        result.ok = true;
        return result;
    }

    const auto file_size = std::filesystem::file_size(filepath, ec);
    if (ec) {
        result.errors.push_back({0, "Failed to read memory file size: " + filepath + " (" + ec.message() + ")"});
        result.ok = false;
        return result;
    }
    if (file_size == 0) {
        // save() never writes zero bytes (the header is always present), so this is a torn or truncated file.
        result.errors.push_back({0, "Memory file is empty (0 bytes), likely truncated by a crash: " + filepath});
        result.ok = false;
        return result;
    }
    if (file_size > MAX_FILE_BYTES) {
        result.errors.push_back({0, "Memory file exceeds maximum size (" + std::to_string(file_size) +
                                        " > " + std::to_string(MAX_FILE_BYTES) + " bytes): " + filepath});
        result.ok = false;
        return result;
    }

    std::ifstream file(filepath, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        result.errors.push_back({0, "Failed to open memory file for reading: " + filepath});
        result.ok = false;
        return result;
    }

    std::ostringstream ss;
    ss << file.rdbuf();
    if (file.bad()) {
        result.errors.push_back({0, "I/O read failure while reading memory file: " + filepath});
        result.ok = false;
        return result;
    }
    return load_from_string(ss.str());
}

MemoryResult MemoryStore::save(const std::string& filepath) const {
    MemoryResult result;
    std::string serialized = serialize();

    if (serialized.size() > MAX_FILE_BYTES) {
        result.errors.push_back({0, "Memory is too large to save (" + std::to_string(serialized.size()) + " > " +
                                        std::to_string(MAX_FILE_BYTES) + " bytes); forget some entries."});
        result.ok = false;
        return result;
    }

    if (!write_file_atomically(filepath, serialized)) {
        result.errors.push_back({0, "Failed to atomically replace memory file '" + filepath + "'."});
        result.ok = false;
        return result;
    }

    result.ok = true;
    return result;
}


namespace {

constexpr std::size_t kSearchSnippetBytes = 200;

std::string lowered_text(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Entry text stays one line and printable so it cannot imitate a TOOL_CALL line to the model.
std::string one_line_snippet(const std::string& content) {
    std::size_t cut = (std::min)(content.size(), kSearchSnippetBytes);
    while (cut > 0 && cut < content.size() && (static_cast<unsigned char>(content[cut]) & 0xC0) == 0x80) --cut;  // codepoint boundary
    std::string out = content.substr(0, cut);
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = ' ';
    }
    return out;
}

} // namespace

std::string search_memory_snippets(const MemoryStore& store, const std::string& keyword,
                                   std::size_t max_hits,
                                   const std::function<bool(const MemoryEntry&)>& allowed) {
    const std::string needle = lowered_text(keyword);
    std::string hits;
    std::size_t count = 0;
    for (const MemoryEntry& entry : store.all()) {
        if (lowered_text(entry.id + "\n" + entry.category + "\n" + entry.content).find(needle) == std::string::npos) continue;
        if (!allowed(entry)) continue;
        if (++count > max_hits) break;
        hits += one_line_snippet(entry.id) + " [" + one_line_snippet(entry.category) + "]: " +
                one_line_snippet(entry.content) + "\n";
    }
    return hits;
}

} // namespace cipher
