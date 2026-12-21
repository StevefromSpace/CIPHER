#ifndef CIPHER_CONFIG_HPP
#define CIPHER_CONFIG_HPP

// ---------------------------------------------------------------------------
// cipher/config.hpp  —  Configuration subsystem
//
// CIPHER reads an optional "cipher.conf" file from the current working
// directory.  When the file is absent, sensible defaults are used and startup
// continues normally.  When the file exists but contains errors, startup
// stops and an error message is printed — silent fallback after a broken
// configuration would hide problems.
//
// File format (key = value):
//   - Lines beginning with '#' (after optional leading whitespace) are
//     comments and are ignored.
//   - Blank lines and whitespace-only lines are ignored.
//   - Each setting is "key = value" (whitespace around '=' is trimmed).
//   - Unknown keys are rejected with a line-number error message.
//   - Values are validated; malformed values are rejected with a message.
//
// Supported keys:
//   log_level   — one of: debug, info, warn, error   (default: info)
//   log_file    — path to an optional log file        (default: empty = stderr only)
//   memory_file — path to the persistent memory file  (default: empty = memory disabled)
//   filesystem_read_root — folder that filesystem.read may read from (default: empty = tool unavailable)
//   orchestration_dir — folder for persistent `job` state and events (default: empty = job commands disabled)
//   orchestration_repo / orchestration_base_sha / orchestration_worktree_root — enable `job task` (paid Claude agent)
//   orchestration_model, orchestration_budget — Claude model and per-call USD cap for that agent
//   orchestration_agent — claude, codex or local; local needs llama_model_path or openclaw_path (default: claude)
//   orchestration_qa — comma list of QA profiles for jobs: check, build, ctest, python (default: check)
//   openclaw_path — absolute path of the OpenClaw CLI for `ask`; local ollama/ models, no tools (default: empty = off)
//   tutor_timeout_seconds — most seconds one `--serve` request may wait for the backend, 1-300 (default: 30)
//   serve_warmup — true makes `--serve` send one throwaway prompt at startup to load the model (default: true)
//   model_tool_calls — true lets `ask` answers request time.now/system.info, each needing owner "yes" (default: false)
//   memory_deny — repeatable; a pattern that refuses memory actions, e.g. `share *` (default: none)
//   llama_model_path — local .gguf file for the in-process llama.cpp backend; needs a
//                      default build (-DCIPHER_WITH_LLAMA=ON) and excludes openclaw_path (default: empty = off)
//   router — off or on; on adds the opt-in router that sends hard prompts to a loopback frontier proxy in `--serve` (default: off)
//   frontier_port / frontier_model — loopback port and model name of the OpenAI-compatible proxy; both needed when router = on
//   frontier_transport — http (loopback proxy, default) claude_cli (runs the local `claude -p`, tool-less) or codex_cli (runs `codex exec`, read-only, tools off); the CLI modes need no frontier_port or key; frontier_model optional, passed as --model
//   frontier_key_env — NAME of the environment variable holding the key; never the key itself (default: CIPHER_FRONTIER_API_KEY)
//   frontier_max_requests_session / _day — request caps, 1-1000000000 (default: 20 / 100)
//   frontier_usage_file — file that keeps the day counters across restarts; unreadable file = frontier refused (default: off)
//   frontier_max_bytes_session / _day — bytes sent plus received caps, 1-1000000000 (default: 40000 / 200000)
//   llama_context_tokens — llama.cpp context window, prompt + answer, 1-1048576 (default: 4096)
//   llama_max_output_tokens — most tokens one answer may generate, 1-2147483647 and below
//                      llama_context_tokens (default: 512)
//   llama_temperature — sampling temperature, a number 0-5; 0 = greedy (default: 0.8)
//
// What is NOT stored here:
//   Passwords, API keys, tokens, or any other secrets.  The example file
//   documents this restriction explicitly.
// ---------------------------------------------------------------------------

#include <string>
#include <vector>

namespace cipher {

// ---------------------------------------------------------------------------
// LogLevel
// The four severity levels used by the logger.  Levels are ordered so that
// numeric comparison works: DEBUG < INFO < WARN < ERROR.
// ---------------------------------------------------------------------------
enum class LogLevel {
    DEBUG = 0,
    INFO  = 1,
    WARN  = 2,
    ERROR = 3,
};

// Returns the canonical lower-case name of a LogLevel ("debug", "info", …).
const char* log_level_name(LogLevel level) noexcept;

// Parses a lower-case string into a LogLevel.
// Returns true and sets `out` on success; returns false on an unknown name.
bool parse_log_level(const std::string& text, LogLevel& out) noexcept;

/**
 * @brief Settings for the in-process llama.cpp backend (the llama_* keys).
 *
 * The owner supplies model_path. CIPHER never downloads or picks a model.
 */
struct LlamaCppConfig {
    std::string model_path;      // Empty = llama.cpp backend off
    int context_tokens{4096};    // prompt + answer must fit in this window
    int max_output_tokens{512};  // generation stops here; must be < context_tokens (config rejects otherwise)
    float temperature{0.8f};     // 0 selects greedy (deterministic) decoding
};

// ---------------------------------------------------------------------------
// Config
// Plain data struct that holds every validated configuration value.
// Construct it via ConfigParser::load() or ConfigParser::defaults().
// ---------------------------------------------------------------------------
struct Config {
    LogLevel    log_level = LogLevel::INFO;  // Minimum level to emit
    std::string log_file;                    // Empty = stderr only
    std::string memory_file;                 // Empty = memory commands disabled
    std::string filesystem_read_root;        // Empty = filesystem.read not registered
    std::string notes_dir;                   // Empty = notes export off; else folder for markdown notes (`note <text>`)
    std::string orchestration_dir;           // Empty = `job` commands disabled
    std::string orchestration_repo;          // Source repository for job worktrees
    std::string orchestration_base_sha;      // Full 40-hex commit job worktrees start from
    std::string orchestration_worktree_root; // Folder of job-<n> worktrees (repo+sha+root enable `job task`)
    std::string orchestration_model = "haiku";  // Claude model for the implementation agent
    std::string orchestration_budget = "0.25";  // Max USD per Claude call
    std::string orchestration_agent = "claude"; // implementation agent: claude, codex or local
    std::string orchestration_qa = "check"; // QA profiles run by the job pipeline
    std::string openclaw_path;               // absolute path of the OpenClaw CLI; empty = off
    double      tutor_timeout_seconds = 30.0; // `--serve` per-request backend timeout, 1-300
    std::string serve_profile = "tutor";     // --serve persona profile
    int         tutor_max_turns = 6;        // --serve: history turns per session (1-20)
    int         tutor_max_reply_bytes = 600; // --serve: reply cap in bytes (50-4000)
    bool        serve_warmup = true;         // --serve: send one throwaway prompt at startup
    bool        cipher_abilities = false;    // --serve: local intents (time, memory, notes, read file)
    std::string cipher_files_dir;            // --serve: folder `read file` may read; empty = off
    std::string web_search_url;              // --serve: https URL with {query}; empty = web search off
    std::string cipher_apps_file;            // --serve: absolute path of the owner-edited apps list; empty = open <app> off
    std::string cipher_reminders_file;       // --serve: absolute path of the reminders file; empty = reminders off
    std::string cipher_calendar_file;        // --serve: absolute path of a local .ics calendar; empty = calendar off
    bool        model_tool_calls = false;    // Effective with any local backend (llama_model_path or openclaw_path)
    bool        router_on = false;           // router = on; needs frontier_port, frontier_model and a local backend
    std::string frontier_transport = "http"; // http, claude_cli or codex_cli
    int         frontier_port = 0;           // loopback port of the frontier proxy; 0 = unset
    std::string frontier_model;              // model name sent to the proxy
    std::string frontier_key_env = "CIPHER_FRONTIER_API_KEY"; // env var NAME, never the key
    int         frontier_max_requests_session = 20;
    int         frontier_max_requests_day = 100;
    int         frontier_max_bytes_session = 40000;
    int         frontier_max_bytes_day = 200000;
    std::string frontier_usage_file;         // empty = day caps reset on restart; else file that keeps them across runs
    std::vector<std::string> memory_deny;    // Blacklist patterns for memory actions ("<action> <id>")
    LlamaCppConfig llama;                    // llama_* keys
};

// ---------------------------------------------------------------------------
// ConfigError
// Describes a single problem found while parsing a configuration file.
// ---------------------------------------------------------------------------
struct ConfigError {
    int         line;     // 1-based line number in the source file (0 = file-level)
    std::string message;  // Human-readable description
};

// ---------------------------------------------------------------------------
// ConfigResult
// Returned by ConfigParser::load().  On success, errors is empty.
// On failure, config holds the last consistent defaults (not a partial parse).
// ---------------------------------------------------------------------------
struct ConfigResult {
    Config                   config;   // Valid config (defaults if load failed)
    std::vector<ConfigError> errors;   // Non-empty when parsing failed

    bool ok() const noexcept { return errors.empty(); }
};

// ---------------------------------------------------------------------------
// ConfigParser
// Stateless helper that reads a key=value file and produces a ConfigResult.
//
// Usage — from a real file:
//   ConfigResult result = ConfigParser::load("cipher.conf");
//
// Usage — from a string (useful in tests):
//   ConfigResult result = ConfigParser::load_from_string("log_level = debug\n");
//
// Usage — get plain defaults (no file):
//   Config cfg = ConfigParser::defaults();
// ---------------------------------------------------------------------------
class ConfigParser {
public:
    // Returns a Config populated with compile-time defaults.
    static Config defaults() noexcept;

    // Reads a file by path and parses it.
    // If the file does not exist, returns defaults() with no errors.
    // If the file cannot be opened for another reason, returns an error.
    static ConfigResult load(const std::string& path);

    // Parses configuration text supplied directly (used in tests).
    static ConfigResult load_from_string(const std::string& text);
};

} // namespace cipher

#endif // CIPHER_CONFIG_HPP
