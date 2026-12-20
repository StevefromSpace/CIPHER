#include "cipher/config.hpp"
#include "cipher/text_util.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include "cipher/tutor.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

// ---------------------------------------------------------------------------
// config.cpp  —  Implementation of the configuration parser
//
// Reading guide for a C++ learner:
//
//  The parser works line by line.  For each line it:
//    1. Strips leading/trailing whitespace.
//    2. Skips blank lines and comment lines (starting with '#').
//    3. Splits on the first '=' to get a key and a value.
//    4. Validates the key against a fixed allowlist.
//    5. Validates the value and stores it in the Config struct.
//
//  If any line fails validation the parse is considered failed.  The caller
//  receives the list of errors and a default Config (not a partial result)
//  so the application always starts from a consistent state.
// ---------------------------------------------------------------------------

namespace cipher {
namespace {

// Accepts only plain decimal digits in 1..max, so "+80", "80x" or "-1" are rejected.
bool parse_positive_int(const std::string& text, long long max, int& out) {
    if (text.empty() || text.size() > 10) return false;  // 10 digits cannot overflow long long
    long long value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value < 1 || value > max) return false;
    out = static_cast<int>(value);
    return true;
}

// An environment variable NAME: letters, digits, underscore, not starting with a digit.
bool is_env_var_name(const std::string& text) {
    if (text.empty() || std::isdigit(static_cast<unsigned char>(text[0]))) return false;
    return std::all_of(text.begin(), text.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    });
}

bool parse_port(const std::string& text, int& out) { return parse_positive_int(text, 65535, out); }

// A token count llama.cpp takes as int32_t.
bool parse_token_count(const std::string& text, int& out) {
    return parse_positive_int(text, std::numeric_limits<std::int32_t>::max(), out);
}

constexpr int kMaxContextTokens = 1048576;
constexpr float kMaxTemperature = 5.0f;

// A finite, non-negative decimal such as "0.8"; "." is the separator whatever the system locale.
bool parse_temperature(const std::string& text, float& out) {
    std::istringstream stream(text);
    stream.imbue(std::locale::classic());
    float value = 0.0f;
    if (!(stream >> value) || stream.peek() != std::char_traits<char>::eof()) return false;
    if (!std::isfinite(value) || value < 0.0f) return false;
    out = value;
    return true;
}

// ---------------------------------------------------------------------------
// trim
// Removes leading and trailing ASCII whitespace from a string.
// Returns the trimmed copy.
// ---------------------------------------------------------------------------
std::string trim(const std::string& s) {
    const auto is_space = [](unsigned char c) { return std::isspace(c) != 0; };
    const auto first = std::find_if_not(s.begin(), s.end(), is_space);
    if (first == s.end()) {
        return {};
    }
    const auto last = std::find_if_not(s.rbegin(), s.rend(), is_space);
    return std::string(first, last.base());
}

// ---------------------------------------------------------------------------
// to_lower
// Returns a lower-cased copy of the string.  Only works correctly for ASCII,
// which is sufficient for configuration key and value names.
// ---------------------------------------------------------------------------
// Keys whose value is stored as given. Path checks happen where the value is used.
struct StringKey { const char* key; std::string Config::*field; };
const StringKey kStringKeys[] = {
    {"log_file", &Config::log_file},  // empty = stderr only; Logger reports bad paths at runtime
    {"memory_file", &Config::memory_file},
    {"filesystem_read_root", &Config::filesystem_read_root},
    {"notes_dir", &Config::notes_dir},
    {"orchestration_dir", &Config::orchestration_dir},
    {"orchestration_repo", &Config::orchestration_repo},
    {"orchestration_base_sha", &Config::orchestration_base_sha},
    {"orchestration_worktree_root", &Config::orchestration_worktree_root},
    {"orchestration_model", &Config::orchestration_model},
    {"orchestration_budget", &Config::orchestration_budget},
    {"orchestration_qa", &Config::orchestration_qa},
    {"cipher_files_dir", &Config::cipher_files_dir},
    {"jarvis_files_dir", &Config::cipher_files_dir},  // old name, still accepted
    {"frontier_usage_file", &Config::frontier_usage_file},
    {"cipher_apps_file", &Config::cipher_apps_file},  // absolute path, checked in apply_table_key
    {"cipher_reminders_file", &Config::cipher_reminders_file},  // absolute path, checked in apply_table_key
    {"cipher_calendar_file", &Config::cipher_calendar_file},    // absolute path, checked in apply_table_key
    {"web_search_url", &Config::web_search_url},  // https + {query}, checked in apply_table_key
};

// Two-word switches such as on/off or true/false.
struct SwitchKey { const char* key; const char* on; const char* off; bool Config::*field; };
const SwitchKey kSwitchKeys[] = {
    {"serve_warmup", "true", "false", &Config::serve_warmup},
    {"model_tool_calls", "true", "false", &Config::model_tool_calls},
    {"router", "on", "off", &Config::router_on},
    {"cipher_abilities", "on", "off", &Config::cipher_abilities},
    {"jarvis_abilities", "on", "off", &Config::cipher_abilities},  // old name, still accepted
};

bool apply_table_key(const std::string& key, const std::string& value, int line_number, ConfigResult& result) {
    for (const auto& k : kStringKeys) {
        if (key == k.key) {
            if ((key == "cipher_reminders_file" || key == "cipher_apps_file" || key == "cipher_calendar_file") &&
                !std::filesystem::path(value).is_absolute()) {
                result.errors.push_back({line_number, "Invalid " + key + " '" + value + "'. Use an absolute path."});
                return true;
            }
            if (key == "web_search_url" && !value.empty() &&
                (value.rfind("https://", 0) != 0 || value.find("{query}") == std::string::npos)) {
                result.errors.push_back({line_number, "Invalid web_search_url '" + value + "'. Use an https:// URL that contains {query}."});
                return true;
            }
            result.config.*k.field = value;
            return true;
        }
    }
    for (const auto& k : kSwitchKeys) {
        if (key == k.key) {
            if (value != k.on && value != k.off) {
                result.errors.push_back({line_number, "Invalid " + key + " '" + value + "'. Use " + k.on + " or " + k.off + "."});
            } else {
                result.config.*k.field = value == k.on;
            }
            return true;
        }
    }
    return false;
}

// Keys that need their own validation. Returns false for an unknown key.
bool apply_checked_key(const std::string& key, const std::string& value, int line_number, ConfigResult& result) {
    if (key == "log_level") {
        LogLevel parsed_level{};
        if (!parse_log_level(to_lower(value), parsed_level)) {
            result.errors.push_back({
                line_number,
                "Invalid log_level '" + value +
                "'. Valid values: debug, info, warn, error."
            });
        } else {
            result.config.log_level = parsed_level;
        }
    } else if (key == "orchestration_agent") {
        if (value != "claude" && value != "local" && value != "codex") {
            result.errors.push_back({line_number, "Invalid orchestration_agent '" + value + "'. Use claude, codex or local."});
        } else {
            result.config.orchestration_agent = value;
        }
    } else if (key == "openclaw_path") {
        if (!std::filesystem::path(value).is_absolute()) {
            result.errors.push_back({line_number, "Invalid openclaw_path '" + value + "'. Use an absolute path."});
        } else {
            result.config.openclaw_path = value;
        }
    } else if (key == "ollama_port" || key == "ollama_model") {
        result.errors.push_back({line_number, key + ": Ollama support was removed. "
                                                  "Use llama_model_path = <path to a .gguf model> instead."});
    } else if (key == "serve_profile") {
        if (find_serve_profile(value) == nullptr) {
            result.errors.push_back({line_number, "Invalid serve_profile '" + value + "'. Use tutor or assistant."});
        } else {
            result.config.serve_profile = value;
        }
    } else if (key == "tutor_max_turns" || key == "tutor_max_reply_bytes") {
        const bool turns = key == "tutor_max_turns";
        const int lo = turns ? 1 : 50;
        const int hi = turns ? 20 : 4000;
        int n = 0;
        if (!parse_positive_int(value, hi, n) || n < lo) {
            result.errors.push_back({line_number, "Invalid " + key + " '" + value + "'. Use a number from " +
                                                      std::to_string(lo) + " to " + std::to_string(hi) + "."});
        } else {
            (turns ? result.config.tutor_max_turns : result.config.tutor_max_reply_bytes) = n;
        }
    } else if (key == "tutor_timeout_seconds") {
        float seconds = 0.0f;
        if (!parse_temperature(value, seconds) || seconds < 1.0f || seconds > 300.0f) {
            result.errors.push_back({line_number, "Invalid tutor_timeout_seconds '" + value + "'. Use a number from 1 to 300."});
        } else {
            result.config.tutor_timeout_seconds = seconds;
        }
    } else if (key == "frontier_transport") {
        if (value != "http" && value != "claude_cli" && value != "codex_cli") {
            result.errors.push_back({line_number, "Invalid frontier_transport '" + value + "'. Use http, claude_cli or codex_cli."});
        } else {
            result.config.frontier_transport = value;
        }
    } else if (key == "frontier_port") {
        if (!parse_port(value, result.config.frontier_port)) {
            result.errors.push_back({line_number, "Invalid frontier_port '" + value + "'. Use a number from 1 to 65535."});
        }
    } else if (key == "frontier_model") {
        if (value.empty()) {
            result.errors.push_back({line_number, "Invalid frontier_model. Give the model name the proxy expects."});
        } else {
            result.config.frontier_model = value;
        }
    } else if (key == "frontier_key_env") {
        if (!is_env_var_name(value)) {
            result.errors.push_back({line_number, "Invalid frontier_key_env '" + value +
                                                      "'. Give the NAME of an environment variable, not the key."});
        } else {
            result.config.frontier_key_env = value;
        }
    } else if (key == "frontier_max_requests_session" || key == "frontier_max_requests_day" ||
               key == "frontier_max_bytes_session" || key == "frontier_max_bytes_day") {
        int* const slot = key == "frontier_max_requests_session" ? &result.config.frontier_max_requests_session
                          : key == "frontier_max_requests_day"   ? &result.config.frontier_max_requests_day
                          : key == "frontier_max_bytes_session"  ? &result.config.frontier_max_bytes_session
                                                                 : &result.config.frontier_max_bytes_day;
        if (!parse_positive_int(value, 1000000000, *slot)) {
            result.errors.push_back({line_number, "Invalid " + key + " '" + value + "'. Use a number from 1 to 1000000000."});
        }
    } else if (key == "memory_deny") {
        if (value.empty()) {
            result.errors.push_back({line_number, "memory_deny needs a pattern, for example 'share *'."});
        } else {
            result.config.memory_deny.push_back(value);
        }
    } else if (key == "llama_model_path") {
        if (value.empty()) {
            result.errors.push_back({line_number, "llama_model_path needs the path of a local .gguf model file."});
        } else {
            result.config.llama.model_path = value;
        }
    } else if (key == "llama_context_tokens" || key == "llama_max_output_tokens") {
        int tokens = 0;
        const bool is_context = key == "llama_context_tokens";
        if (!parse_token_count(value, tokens) || (is_context && tokens > kMaxContextTokens)) {
            result.errors.push_back({line_number, "Invalid " + key + " '" + value + "'. Use a whole number from 1 to " +
                                                      (is_context ? "1048576." : "2147483647.")});
        } else if (key == "llama_context_tokens") {
            result.config.llama.context_tokens = tokens;
        } else {
            result.config.llama.max_output_tokens = tokens;
        }
    } else if (key == "llama_temperature") {
        float temperature = 0.0f;
        if (!parse_temperature(value, temperature) || temperature > kMaxTemperature) {
            result.errors.push_back({line_number, "Invalid llama_temperature '" + value + "'. Use a number from 0 to 5, such as 0.8; 0 means greedy."});
        } else {
            result.config.llama.temperature = temperature;
        }
    } else {
        return false;
    }
    return true;
}

// Rules across keys, checked on the final values so key order does not matter.
void check_combinations(ConfigResult& result) {
    // One backend serves `ask`. Choosing between two silently would hide which one sees the owner's prompts.
    if (!result.config.llama.model_path.empty() + !result.config.openclaw_path.empty() > 1) {
        result.errors.push_back({0, "Set only one of llama_model_path or openclaw_path. `ask` uses one backend."});
    }

    // Fail closed: the router must not start half configured, or without a local backend to fall back to.
    if (result.config.router_on) {
        if (result.config.frontier_transport == "http" && (result.config.frontier_port == 0 || result.config.frontier_model.empty())) {
            result.errors.push_back({0, "router = on needs frontier_port and frontier_model."});
        }
    }

    // Checked on the final values, so key order does not matter; the backend relies on this too.
    if (result.config.llama.max_output_tokens >= result.config.llama.context_tokens) {
        result.errors.push_back({0, "llama_max_output_tokens (" + std::to_string(result.config.llama.max_output_tokens) +
                                        ") must be below llama_context_tokens (" +
                                        std::to_string(result.config.llama.context_tokens) + ")."});
    }

    if (result.config.orchestration_agent == "local" &&
        result.config.llama.model_path.empty() && result.config.openclaw_path.empty()) {
        result.errors.push_back({0, "orchestration_agent=local needs llama_model_path or openclaw_path."});
    }
}

// ---------------------------------------------------------------------------
// parse_lines
// Core parsing logic shared by load() and load_from_string().
// Returns a ConfigResult; errors is non-empty if any line failed.
// ---------------------------------------------------------------------------
ConfigResult parse_lines(std::istream& stream) {
    ConfigResult result;
    result.config = ConfigParser::defaults();  // Start with valid defaults.

    std::string line;
    int line_number = 0;

    while (std::getline(stream, line)) {
        ++line_number;

        // Remove a trailing '\r' so Windows-style CRLF files work on both
        // platforms.  std::getline strips '\n'; we strip '\r' here.
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        const std::string trimmed = trim(line);

        // Skip blank lines and comments.
        if (trimmed.empty() || trimmed.front() == '#') {
            continue;
        }

        // Every non-comment line must contain '='.
        const auto eq_pos = trimmed.find('=');
        if (eq_pos == std::string::npos) {
            result.errors.push_back({
                line_number,
                "Expected 'key = value' but found no '=' on this line."
            });
            continue;
        }

        const std::string key   = trim(to_lower(trimmed.substr(0, eq_pos)));
        const std::string value = trim(trimmed.substr(eq_pos + 1));

        if (!apply_table_key(key, value, line_number, result) && !apply_checked_key(key, value, line_number, result)) {
            // Reject unknown keys so that misspelled settings are visible.
            result.errors.push_back({
                line_number,
                "Unknown configuration key '" + key +
                "'. Check the spelling against cipher.conf.example."
            });
        }
    }

    check_combinations(result);

    // If any errors occurred, reset the config to safe defaults so the caller
    // always receives a consistent state.
    if (!result.ok()) {
        result.config = ConfigParser::defaults();
    }

    return result;
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

const char* log_level_name(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::DEBUG: return "debug";
        case LogLevel::INFO:  return "info";
        case LogLevel::WARN:  return "warn";
        case LogLevel::ERROR: return "error";
    }
    return "info"; // unreachable, satisfies compiler
}

bool parse_log_level(const std::string& text, LogLevel& out) noexcept {
    if (text == "debug") { out = LogLevel::DEBUG; return true; }
    if (text == "info")  { out = LogLevel::INFO;  return true; }
    if (text == "warn")  { out = LogLevel::WARN;  return true; }
    if (text == "error") { out = LogLevel::ERROR; return true; }
    return false;
}

Config ConfigParser::defaults() noexcept {
    Config cfg;
    cfg.log_level = LogLevel::INFO;
    cfg.log_file  = "";
    cfg.memory_file = "";
    cfg.filesystem_read_root = "";
    cfg.notes_dir = "";
    cfg.orchestration_dir = "";
    cfg.orchestration_qa = "check";
    cfg.orchestration_repo = "";
    cfg.orchestration_base_sha = "";
    cfg.orchestration_worktree_root = "";
    cfg.orchestration_model = "haiku";
    cfg.orchestration_budget = "0.25";
    cfg.tutor_timeout_seconds = 30.0;
    cfg.model_tool_calls = false;
    cfg.serve_warmup = true;
    cfg.tutor_max_turns = 6;
    cfg.tutor_max_reply_bytes = 600;
    return cfg;
}

ConfigResult ConfigParser::load(const std::string& path) {
    // std::ifstream cannot tell "missing" from "unreadable", so check existence first.
    // A missing file is optional and yields defaults; an existing file that cannot
    // be read is an error and is never silently replaced by defaults.
    std::error_code ec;
    const bool exists = std::filesystem::exists(path, ec);
    ConfigResult result;

    if (!ec && !exists) {
        result.config = defaults();
        return result;
    }
    if (!ec && std::filesystem::is_directory(path, ec)) {
        result.config = defaults();
        result.errors.push_back({0, "Configuration path '" + path + "' is a directory, not a file."});
        return result;
    }

    std::ifstream file(path);
    if (ec || !file.is_open()) {
        result.config = defaults();
        result.errors.push_back({0, "Cannot read configuration file '" + path +
                                     "'. Check that it exists and is readable."});
        return result;
    }

    return parse_lines(file);
}

ConfigResult ConfigParser::load_from_string(const std::string& text) {
    std::istringstream stream(text);
    return parse_lines(stream);
}

} // namespace cipher
