// ---------------------------------------------------------------------------
// src/memory.cpp  —  Persistent Memory Subsystem Implementation
// ---------------------------------------------------------------------------

#include "cipher/memory.hpp"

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
std::string trim(const std::string& str) {
    auto start = str.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return "";
    }
    auto end = str.find_last_not_of(" \t\r\n");
    return str.substr(start, end - start + 1);
}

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

// Per-process unique temp name so a REPL and a --serve process never share one.
std::string unique_temp_path(const std::string& filepath) {
    static std::atomic<unsigned> counter{0};
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    return filepath + ".tmp." + std::to_string(pid) + "." + std::to_string(counter.fetch_add(1));
}

// Forces file (or, on POSIX, directory) data to stable storage. Returns false on failure.
bool sync_to_disk(const std::string& path, bool is_directory) {
#if defined(_WIN32)
    if (is_directory) return true;  // MoveFileEx(MOVEFILE_WRITE_THROUGH) covers the rename on Windows
    HANDLE h = CreateFileW(std::filesystem::path(path).wstring().c_str(), GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
#else
    const int fd = ::open(path.c_str(), is_directory ? (O_RDONLY | O_DIRECTORY) : O_RDONLY);
    if (fd < 0) return false;
    const bool ok = ::fsync(fd) == 0;
    ::close(fd);
    return ok;
#endif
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

MemoryResult MemoryStore::load_from_string(const std::string& text) {
    MemoryResult result;
    std::istringstream ss(text);
    std::string line;
    int line_number = 0;

    int parsed_schema = -1;
    bool has_schema_header = false;
    int expected_entry_count = -1;

    std::vector<MemoryEntry> temp_entries;
    std::optional<MemoryEntry> current_entry;
    std::unordered_set<std::string> seen_ids;
    bool over_cap = false;

    // Check if the input is purely empty or whitespace
    bool has_any_content = false;

    while (std::getline(ss, line)) {
        // Stop early: a file past the entry cap is rejected anyway, so don't parse the rest.
        if (seen_ids.size() > max_entries_) {
            over_cap = true;
            break;
        }
        ++line_number;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::string trimmed = trim(line);

        // Skip blank lines and comments
        if (trimmed.empty() || trimmed[0] == '#') {
            continue;
        }

        has_any_content = true;

        // Check for section header [entry:<id>]
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            std::string section_name = trimmed.substr(1, trimmed.size() - 2);

            // Commit previous entry if open
            if (current_entry) {
                temp_entries.push_back(*current_entry);
                current_entry.reset();
            }

            const std::string prefix = "entry:";
            if (section_name.rfind(prefix, 0) == 0) {
                std::string entry_id = section_name.substr(prefix.size());
                if (!is_valid_id(entry_id)) {
                    result.errors.push_back({line_number, "Invalid entry section identifier '" + entry_id + "'."});
                    continue;
                }

                // Check for duplicate entry IDs
                if (seen_ids.count(entry_id)) {
                    result.errors.push_back({line_number, "Duplicate memory entry ID '" + entry_id + "'."});
                    continue;
                }

                seen_ids.insert(entry_id);
                current_entry = MemoryEntry{};
                current_entry->id = entry_id;
                current_entry->category = "general";
            } else {
                result.errors.push_back({line_number, "Unknown section header '[" + section_name + "]'."});
            }
            continue;
        }

        // Key = Value parsing
        auto eq_pos = line.find('=');
        if (eq_pos == std::string::npos) {
            result.errors.push_back({line_number, "Syntax error: Expected 'key = value' or '[section]'."});
            continue;
        }

        std::string key = trim(line.substr(0, eq_pos));
        std::string raw_val = line.substr(eq_pos + 1);

        if (key.empty()) {
            result.errors.push_back({line_number, "Syntax error: Missing key before '='."});
            continue;
        }

        if (current_entry) {
            // Inside an entry section
            if (key == "content") {
                // Strip only the single space separator after '=' if present, preserving leading/trailing content spaces
                if (!raw_val.empty() && raw_val.front() == ' ') {
                    raw_val.erase(0, 1);
                }
                current_entry->content = unescape_content(raw_val);
            } else {
                std::string val = trim(raw_val);
                if (key == "category") {
                    if (!is_valid_category(val)) {
                        result.errors.push_back({line_number, "Invalid category '" + val + "': must not contain control characters or leading/trailing whitespace."});
                    } else {
                        current_entry->category = val.empty() ? "general" : val;
                    }
                } else if (key == "created_at") {
                    if (!is_integer(val)) {
                        result.errors.push_back({line_number, "Invalid created_at timestamp '" + val + "': must be an integer."});
                    } else {
                        try {
                            current_entry->created_at = std::stoll(val);
                        } catch (...) {
                            result.errors.push_back({line_number, "Timestamp out of range '" + val + "'."});
                        }
                    }
                } else if (key == "updated_at") {
                    if (!is_integer(val)) {
                        result.errors.push_back({line_number, "Invalid updated_at timestamp '" + val + "': must be an integer."});
                    } else {
                        try {
                            current_entry->updated_at = std::stoll(val);
                        } catch (...) {
                            result.errors.push_back({line_number, "Timestamp out of range '" + val + "'."});
                        }
                    }
                } else {
                    result.errors.push_back({line_number, "Unknown entry attribute '" + key + "'."});
                }
            }
        } else {
            // Top-level store metadata
            std::string val = trim(raw_val);
            if (key == "schema_version") {
                if (!is_integer(val)) {
                    result.errors.push_back({line_number, "Invalid schema_version value '" + val + "': must be an integer."});
                } else {
                    try {
                        parsed_schema = std::stoi(val);
                        has_schema_header = true;
                        if (parsed_schema < 0 || parsed_schema > CURRENT_SCHEMA_VERSION) {
                            result.errors.push_back({line_number, "Unsupported schema version " + val +
                                                    ". Supported versions: 0, " + std::to_string(CURRENT_SCHEMA_VERSION) + "."});
                        }
                    } catch (...) {
                        result.errors.push_back({line_number, "Schema version out of range: '" + val + "'."});
                    }
                }
            } else if (key == "entry_count") {
                if (!is_integer(val)) {
                    result.errors.push_back({line_number, "Invalid entry_count value '" + val + "'."});
                } else {
                    try {
                        expected_entry_count = std::stoi(val);
                        if (expected_entry_count < 0) {
                            result.errors.push_back({line_number, "Invalid entry_count value '" + val + "': must not be negative."});
                        }
                    } catch (...) {
                        result.errors.push_back({line_number, "Entry count out of range: '" + val + "'."});
                    }
                }
            } else {
                // Legacy v0 format detection: flat key = value records without [entry:...] sections
                if (!has_schema_header) {
                    parsed_schema = LEGACY_SCHEMA_VERSION;
                }

                if (parsed_schema == LEGACY_SCHEMA_VERSION) {
                    // Legacy migration: key is ID, val is content
                    if (!is_valid_id(key)) {
                        result.errors.push_back({line_number, "Legacy entry ID '" + key + "' is invalid."});
                    } else if (seen_ids.count(key)) {
                        result.errors.push_back({line_number, "Duplicate legacy entry ID '" + key + "'."});
                    } else {
                        seen_ids.insert(key);
                        MemoryEntry leg;
                        leg.id = key;
                        leg.category = "general";
                        // Strip only single space delimiter for legacy format too
                        if (!raw_val.empty() && raw_val.front() == ' ') {
                            raw_val.erase(0, 1);
                        }
                        leg.content = unescape_content(raw_val);
                        int64_t now = current_timestamp();
                        leg.created_at = now;
                        leg.updated_at = now;
                        temp_entries.push_back(leg);
                    }
                } else {
                    result.errors.push_back({line_number, "Unknown top-level property '" + key + "'."});
                }
            }
        }
    }

    // Flush last entry
    if (current_entry) {
        temp_entries.push_back(*current_entry);
    }

    // Check entry count if header explicitly provided one
    if (!over_cap && expected_entry_count >= 0 && static_cast<int>(temp_entries.size()) != expected_entry_count) {
        result.errors.push_back({line_number, "Mismatched entry count: header specifies " +
                                 std::to_string(expected_entry_count) + " entries, but " +
                                 std::to_string(temp_entries.size()) + " were parsed."});
    }

    // If completely empty file, treat as valid clean empty store
    if (!has_any_content) {
        clear();
        result.ok = true;
        return result;
    }

    if (result.errors.empty() && (over_cap || temp_entries.size() > max_entries_)) {
        result.errors.push_back({0, "Memory file has more than " + std::to_string(max_entries_) +
                                 " entries, over the limit of " + std::to_string(max_entries_) + "."});
    }

    if (!result.errors.empty()) {
        result.ok = false;
        return result;
    }

    // Schema Migration & Commit
    // If legacy schema 0 was parsed, automatically migrate to current schema 1
    if (parsed_schema == LEGACY_SCHEMA_VERSION) {
        schema_version_ = CURRENT_SCHEMA_VERSION;
    } else {
        schema_version_ = (parsed_schema != -1) ? parsed_schema : CURRENT_SCHEMA_VERSION;
    }

    entries_ = std::move(temp_entries);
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

    const std::string temp_path = unique_temp_path(filepath);

    // Write to temporary file first
    {
        std::ofstream tmp_file(temp_path, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!tmp_file.is_open()) {
            result.errors.push_back({0, "Failed to open temporary file for write: " + temp_path});
            result.ok = false;
            return result;
        }

        tmp_file.write(serialized.data(), serialized.size());
        tmp_file.flush();

        if (!tmp_file.good()) {
            result.errors.push_back({0, "Failed writing complete payload to temporary file: " + temp_path});
            tmp_file.close();
            std::error_code rm_ec;
            std::filesystem::remove(temp_path, rm_ec);
            result.ok = false;
            return result;
        }
    }

    // Data must be on disk before the rename, or a crash can leave a renamed but empty file.
    if (!sync_to_disk(temp_path, false)) {
        result.errors.push_back({0, "Failed to flush temporary file to disk: " + temp_path});
        std::error_code rm_ec;
        std::filesystem::remove(temp_path, rm_ec);
        result.ok = false;
        return result;
    }

    // Atomic replacement: rename temporary file to target path
#if defined(_WIN32)
    std::wstring temp_w = std::filesystem::path(temp_path).wstring();
    std::wstring target_w = std::filesystem::path(filepath).wstring();

    if (!MoveFileExW(temp_w.c_str(), target_w.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD err = GetLastError();
        result.errors.push_back({0, "Failed to atomically replace memory file '" + filepath +
                                 "' (Win32 error " + std::to_string(err) + ")."});
        std::error_code rm_tmp_ec;
        std::filesystem::remove(temp_path, rm_tmp_ec);
        result.ok = false;
        return result;
    }
#else
    std::error_code rename_ec;
    std::filesystem::rename(temp_path, filepath, rename_ec);

    if (rename_ec) {
        result.errors.push_back({0, "Failed to atomically replace memory file '" + filepath +
                                 "': " + rename_ec.message()});
        std::error_code rm_tmp_ec;
        std::filesystem::remove(temp_path, rm_tmp_ec);
        result.ok = false;
        return result;
    }
    std::filesystem::path parent = std::filesystem::path(filepath).parent_path();
    if (parent.empty()) parent = ".";
    if (!sync_to_disk(parent.string(), true)) {
        result.errors.push_back({0, "Failed to flush memory directory to disk: " + parent.string()});
        result.ok = false;
        return result;
    }
#endif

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
