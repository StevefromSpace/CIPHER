#include "cipher/ask_commands.hpp"
#include "cipher/cipher_core.hpp"
#include "cipher/config.hpp"
#include "cipher/claude_cli_transport.hpp"
#include "cipher/codex_cli_transport.hpp"
#include "cipher/frontier_backend.hpp"
#include "cipher/logger.hpp"
#ifdef CIPHER_WITH_LLAMA
#include "cipher/llama_backend.hpp"
#endif
#include "cipher/memory_commands.hpp"
#include "cipher/model_tool_loop.hpp"
#include "cipher/orchestration/coding_preview.hpp"
#include "cipher/orchestration/executable_resolver.hpp"
#include "cipher/orchestration/gh_process_runner.hpp"
#include "cipher/orchestration/implementation_rig.hpp"
#include "cipher/orchestration/pipeline_roles.hpp"
#include "cipher/orchestration/process_runner.hpp"
#include "cipher/orchestration/job_commands.hpp"
#include "cipher/notes.hpp"
#include "cipher/openclaw_backend.hpp"
#include "cipher/router_backend.hpp"
#include "cipher/serve_mode.hpp"
#include "cipher/tool_commands.hpp"
#include "cipher/tool_registry.hpp"

#include <exception>
#include <filesystem>
#include <iostream>
#include <system_error>
#include <memory>
#include <string>

// ---------------------------------------------------------------------------
// main.cpp  —  Terminal entry point for CIPHER
//
// Startup sequence:
//   1. Load configuration from "cipher.conf" (optional; defaults are used
//      when the file is absent).
//   2. Initialise the logger using the configured level and log file.
//   3. Log the startup event.
//   4. Run the command loop.
//   5. Log the shutdown event.
//
// Configuration errors stop startup with a clear message.  A missing config
// file is not an error — CIPHER is useful out of the box with no setup.
//
// Why is the logger initialised in main and not inside CipherCore?
//   Keeping the Logger in main keeps the core independent of I/O policy.
//   The core only knows how to execute commands; it does not decide where
//   diagnostic messages go.  This makes the core easier to test.
// ---------------------------------------------------------------------------

static constexpr const char* CONFIG_FILE = "cipher.conf";

namespace {

// Prints config or memory errors as "  Line N: msg" (or "  msg" when there is no line).
template <typename Errors>
void print_errors(const Errors& errors) {
    for (const auto& err : errors) {
        if (err.line > 0) {
            std::cerr << "  Line " << err.line << ": " << err.message << '\n';
        } else {
            std::cerr << "  " << err.message << '\n';
        }
    }
}

// The local backends are opt-in; config allows at most one. With neither set, `ask` reports that it is disabled.
// Returns false when startup must stop (a configured model cannot be used).
bool make_local_backend(const cipher::Config& cfg, cipher::Logger& log,
                        std::unique_ptr<cipher::IAssistantBackend>& backend) {
    if (!cfg.openclaw_path.empty()) {
        cipher::OpenClawConfig openclaw_config;
        openclaw_config.cli_path = cfg.openclaw_path;
        backend = std::make_unique<cipher::OpenClawBackend>(openclaw_config);
    } else if (!cfg.llama.model_path.empty()) {
#ifdef CIPHER_WITH_LLAMA
        auto llama = std::make_unique<cipher::LlamaCppBackend>(cfg.llama);
        // The owner asked for this model; a model that does not load stops startup instead of disabling `ask`.
        if (!llama->is_available()) {
            std::cerr << "CIPHER: " << llama->load_error() << '\n';
            return false;
        }
        log.info("llama.cpp model loaded in-process: " + cfg.llama.model_path);
        backend = std::move(llama);
#else
        std::cerr << "CIPHER: llama_model_path is set, but this build has no llama.cpp backend. "
                     "Rebuild without -DCIPHER_WITH_LLAMA=OFF or remove the key.\n";
        return false;
#endif
    }
    return true;
}

// Model tool calls are opt-in and work with either local backend through the same text TOOL_CALL protocol.
// They share the owner's registry, so the owner's policy also gates them and `tool log` shows them with
// origin=model. Only the fixed offered list is exposed.
std::unique_ptr<cipher::ModelToolLoop> make_tool_loop(const cipher::Config& cfg, cipher::IAssistantBackend* backend,
                                                      cipher::ToolCommands& tools) {
    std::unique_ptr<cipher::ModelToolLoop> tool_loop;
    if (backend && cfg.model_tool_calls) {
        tool_loop = std::make_unique<cipher::ModelToolLoop>(
            *backend, tools.registry(),
            [](const std::string& tool_id, const std::string& description, const std::string& target) {
                std::cout << "The model asks to run '" << tool_id << "' (" << description << ")";
                if (!target.empty()) std::cout << " on '" << target << "'";
                std::cout << ". Type exact yes to allow: " << std::flush;
                std::string answer;
                return std::getline(std::cin, answer) && answer == "yes";
            },
            120.0, cipher::model_offered_tool_ids());
    } else if (cfg.model_tool_calls) {
        std::cerr << "model_tool_calls is set but no local backend is configured; model tool calls stay off.\n";
    }
    return tool_loop;
}

// Serve mode: stdout carries only protocol lines (logs go to stderr), no banner, no REPL commands.
int run_serve_mode(const cipher::Config& cfg, cipher::Logger& log, cipher::IAssistantBackend* local,
                   cipher::MemoryCommands& memory) {
    cipher::ServeOptions serve_options;
    serve_options.profile = cfg.serve_profile;
    serve_options.max_turns = static_cast<std::size_t>(cfg.tutor_max_turns);
    serve_options.max_reply_bytes = static_cast<std::size_t>(cfg.tutor_max_reply_bytes);
    serve_options.warmup = cfg.serve_warmup;
    serve_options.memory = &memory;
    serve_options.abilities = cfg.cipher_abilities;
    serve_options.notes_dir = cfg.notes_dir;
    serve_options.files_dir = cfg.cipher_files_dir;
    serve_options.memory_file = cfg.memory_file;
    serve_options.reminders_file = cfg.cipher_reminders_file;
    serve_options.calendar_file = cfg.cipher_calendar_file;
    serve_options.apps_file = cfg.cipher_apps_file;
    serve_options.web_search_url = cfg.web_search_url;
    serve_options.other_private_files = {CONFIG_FILE, cfg.log_file, cfg.frontier_usage_file,
                                        cfg.cipher_reminders_file, cfg.cipher_apps_file,
                                        cfg.cipher_calendar_file};
    // Opt-in router (router = on): hard prompts may go to the loopback frontier proxy, everything else stays local.
    // Config already guarantees port, model and a local backend; the key is checked here so startup fails closed.
    std::unique_ptr<cipher::FrontierBackend> frontier;
    std::unique_ptr<cipher::RouterBackend> router;
    std::unique_ptr<cipher::orchestration::SystemProcessRunner> cli_runner;  // outlives the transport below
    if (cfg.router_on) {
        cipher::FrontierConfig frontier_config;
        frontier_config.port = cfg.frontier_port;
        frontier_config.model = cfg.frontier_model;
        const bool use_codex = cfg.frontier_transport == "codex_cli";
        const bool use_cli = use_codex || cfg.frontier_transport == "claude_cli";
        frontier_config.cli = use_cli;
        // The CLI transports refuse longer prompts; refusing here keeps them from being charged first.
        if (use_cli) frontier_config.max_prompt_bytes = use_codex ? cipher::kCodexCliMaxPromptBytes : cipher::kClaudeCliMaxPromptBytes;
        if (!use_cli) frontier_config.api_key = cipher::read_env_value(cfg.frontier_key_env);
        frontier_config.limits = {static_cast<std::size_t>(cfg.frontier_max_requests_session),
                                  static_cast<std::size_t>(cfg.frontier_max_requests_day),
                                  static_cast<std::size_t>(cfg.frontier_max_bytes_session),
                                  static_cast<std::size_t>(cfg.frontier_max_bytes_day)};
        frontier_config.usage_file = cfg.frontier_usage_file;
        const std::string problem = cipher::validate_frontier_config(frontier_config);
        if (!problem.empty()) {
            std::cerr << "CIPHER: router = on, but " << problem << " Set the " << cfg.frontier_key_env
                      << " environment variable or turn the router off.\n";
            return 1;
        }
        cipher::FrontierTransport transport = cipher::frontier_loopback_transport;
        if (use_cli) {
            const std::string cli_name = use_codex ? "codex" : "claude";
            const std::string cli_path = use_codex ? cipher::find_codex_executable()
                                                   : cipher::orchestration::find_executable_on_path("claude");
            if (cli_path.empty()) {
                std::cerr << "CIPHER: frontier_transport = " << cfg.frontier_transport << ", but no " << cli_name
                          << " executable is on PATH.\n";
                return 1;
            }
            cli_runner = std::make_unique<cipher::orchestration::SystemProcessRunner>(65536);  // output cap
            if (use_codex) {
                std::error_code temp_error;  // neutral cwd: codex never sees the project folder
                const std::string neutral_dir = std::filesystem::temp_directory_path(temp_error).string();
                transport = cipher::make_codex_cli_transport(*cli_runner, cli_path, neutral_dir);
            } else {
                transport = cipher::make_claude_cli_transport(*cli_runner, cli_path);
            }
        }
        frontier = std::make_unique<cipher::FrontierBackend>(frontier_config, transport,
                                                             [&log](const std::string& m) { log.info(m); });
        router = std::make_unique<cipher::RouterBackend>(local, frontier.get(), true);
        serve_options.allow_remote = true;
        serve_options.warmup_backend = local;  // a warmup must never cost a frontier call
        if (local == nullptr) serve_options.warmup = false;  // frontier-only: nothing local to warm
        log.info(use_cli ? "router on: frontier via " + cfg.frontier_transport
                         : "router on: frontier port " + std::to_string(cfg.frontier_port) + ", model " + cfg.frontier_model);
    }
    return cipher::run_serve(router ? static_cast<cipher::IAssistantBackend*>(router.get()) : local, std::cin, std::cout, cfg.tutor_timeout_seconds, serve_options);
}

// Orchestration jobs are opt-in: with no orchestration_dir the `job` commands fall through to the core.
// Returns false when startup must stop.
bool make_job_commands(const cipher::Config& cfg, cipher::IAssistantBackend* local,
                       std::unique_ptr<cipher::JobCommands>& jobs) {
    if (!cfg.orchestration_dir.empty()) {
        try {
            cipher::JobCommands::ExecutorFactory factory;
            if (!cfg.orchestration_repo.empty() && !cfg.orchestration_base_sha.empty() &&
                !cfg.orchestration_worktree_root.empty()) {
                cipher::orchestration::RigConfig rig;
                rig.repository = cfg.orchestration_repo;
                rig.base_sha = cfg.orchestration_base_sha;
                rig.worktree_root = cfg.orchestration_worktree_root;
                rig.model = cfg.orchestration_model;
                rig.max_budget_usd = cfg.orchestration_budget;
                rig.qa_profiles = cfg.orchestration_qa;
                if (cfg.orchestration_agent == "codex") {
                    rig.agent = "codex";
                    // the default model name is Claude's; codex then uses its own CLI default
                    if (cfg.orchestration_model == "haiku") rig.model.clear();
                }
                if (cfg.orchestration_agent == "local") {
                    rig.agent = "local";
                    rig.local_backend = local;
                    rig.local_family = !cfg.llama.model_path.empty() ? "llama" : "openclaw";
                }
                factory = [rig](int issue, const std::string& task) {
                    return std::make_unique<cipher::orchestration::ImplementationRig>(rig, issue, task);
                };
            }
            // CI observation is read-only gh; without gh on PATH `job ci` reports itself unavailable.
            cipher::JobCommands::CiObserver ci;
            try {
                const std::string gh = cipher::orchestration::resolve_executable_on_path("gh");
                ci = [gh, repo = cfg.orchestration_repo](const cipher::orchestration::JobRecord& job, int pr) {
                    cipher::orchestration::SystemProcessRunner runner(1 << 20);
                    cipher::orchestration::GhProcessRunner gh_runner(runner, gh, 60000, repo);
                    cipher::orchestration::GhAdapter adapter(gh_runner);
                    return cipher::orchestration::observe_ci(job, adapter, pr);
                };
            } catch (const std::exception&) {
            }
            jobs = std::make_unique<cipher::JobCommands>(cfg.orchestration_dir, nullptr, factory, ci);
        } catch (const std::exception& error) {
            std::cerr << "CIPHER: could not open orchestration_dir '" << cfg.orchestration_dir
                      << "': " << error.what() << '\n';
            return false;
        }
    }
    return true;
}

int run_repl(const cipher::Config& cfg, cipher::Logger& log, cipher::MemoryCommands& memory,
             cipher::ToolCommands& tools, cipher::JobCommands* jobs, cipher::AskCommands& ask) {
    cipher::CipherCore core;
    std::cout << "CIPHER v" << cipher::CipherCore::version() << '\n';
    std::cout << "Contextual Intelligence Platform for Home, Enterprise & Research\n";
    std::cout << "Type 'help' to begin. This build runs locally; `ask` needs llama_model_path (or openclaw_path) in cipher.conf.\n\n";

    std::string input;
    const cipher::NotesExporter notes(cfg.notes_dir);
    while (true) {
        std::cout << "CIPHER> ";
        if (!std::getline(std::cin, input)) {
            std::cout << "\nInput closed. CIPHER session ended.\n";
            log.info("CIPHER session ended (input stream closed)");
            break;
        }

        input = cipher::strip_utf8_bom(input);

        try {
            const cipher::MemoryCommandResult memory_reply = memory.execute(input);
            if (memory_reply.handled) {
                std::cout << memory_reply.text << '\n';
                continue;
            }

            std::string note_reply;
            if (cipher::handle_note_command(notes, input, note_reply)) {
                std::cout << note_reply << '\n';
                continue;
            }

            const cipher::ToolCommandResult tool_reply = tools.execute(input);
            if (tool_reply.handled) {
                std::cout << tool_reply.text << '\n';
                continue;
            }

            if (jobs) {
                const cipher::JobCommandResult job_reply = jobs->execute(input);
                if (job_reply.handled) {
                    std::cout << job_reply.text << '\n';
                    continue;
                }
            }

            const cipher::AskCommandResult ask_reply = ask.execute(input);
            if (ask_reply.handled) {
                if (!ask_reply.shared_memory_id.empty()) {
                    log.info("ask --memory: memory id '" + ask_reply.shared_memory_id + "' passed to the local backend");
                }
                std::cout << ask_reply.text << '\n';
                continue;
            }

            const cipher::CommandResponse response = core.execute(input);
            if (!response.text.empty()) {
                std::cout << response.text << '\n';
            }
            // Same leading-whitespace trim as CipherCore, so the runtime line appears only for a bare `status`.
            const std::size_t status_start = input.find_first_not_of(" \t\r\n");
            if (status_start != std::string::npos && input.substr(status_start) == "status") {
                std::cout << ask.runtime_status() << '\n';
            }
            if (!memory_reply.text.empty()) {
                std::cout << memory_reply.text << '\n';
            }
            if (response.exit_requested) {
                log.info("CIPHER session ended (user request)");
                break;
            }
        } catch (const std::exception& e) {
            std::cout << "Error: command failed: " << e.what() << '\n';
            log.error(std::string("REPL command failed: ") + e.what());
        } catch (...) {
            std::cout << "Error: command failed (unknown error).\n";
            log.error("REPL command failed: unknown exception");
        }
    }

    // -----------------------------------------------------------------------
    // 5. Log shutdown.
    // -----------------------------------------------------------------------
    log.info("CIPHER shutdown complete");
    return 0;
}

} // namespace

// `cipher preview <folder> "<task>"`: DECISIONS 33. Shows a diff from a throwaway worktree; never commits or pushes.
int run_preview(const cipher::Config& cfg, int argc, char** argv, cipher::IAssistantBackend* local) {
    if (argc != 4) {
        std::cerr << "usage: cipher preview <folder> \"<task>\"\n";
        return 2;
    }
    try {
        namespace orch = cipher::orchestration;
        orch::SystemProcessRunner runner(1 << 20);
        orch::PreviewSettings settings;
        settings.git_executable = orch::resolve_executable_on_path("git");
        settings.repository = argv[2];
        settings.worktree_root = std::filesystem::temp_directory_path() / "cipher-preview";
        settings.task = argv[3];
        if (cfg.orchestration_agent == "local") settings.write_policy = orch::WritePolicy::DocsOnly;  // same as jobs
        std::string model = cfg.orchestration_model;
        if (cfg.orchestration_agent == "codex" && model == "haiku") model.clear();
        const auto agent = orch::make_preview_agent(cfg.orchestration_agent, model, cfg.orchestration_budget, runner, local);
        const orch::PreviewResult result = orch::run_coding_preview(settings, runner, *agent);
        std::cout << orch::format_preview(result) << '\n';
        return result.ok ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "CIPHER: preview failed: " << error.what() << '\n';
        return 1;
    }
}

int main(int argc, char** argv) {
    // -----------------------------------------------------------------------
    // 1. Load configuration.
    // -----------------------------------------------------------------------
    const cipher::ConfigResult cfg_result = cipher::ConfigParser::load(CONFIG_FILE);

    if (!cfg_result.ok()) {
        std::cerr << "CIPHER: configuration error(s) in '" << CONFIG_FILE << "':\n";
        print_errors(cfg_result.errors);
        std::cerr << "Fix the errors above and restart CIPHER.\n";
        return 1;
    }

    const cipher::Config& cfg = cfg_result.config;

    // -----------------------------------------------------------------------
    // 2. Initialise the logger.
    // -----------------------------------------------------------------------
    cipher::Logger log(cfg.log_level, cfg.log_file);

    // -----------------------------------------------------------------------
    // 3. Log startup.
    // -----------------------------------------------------------------------
    log.info("CIPHER v" + std::string(cipher::CipherCore::version()) + " starting");

    // Log the effective configuration regardless of whether it came from a
    // file or defaults.  We do not claim the file was loaded here because
    // ConfigParser::load() returns ok() for both "file absent" (defaults) and
    // "file parsed successfully" — we cannot distinguish them without adding
    // extra state.  "Configuration active" is always accurate.
    log.debug("Configuration active (log_level=" +
              std::string(cipher::log_level_name(cfg.log_level)) + ")");


    // -----------------------------------------------------------------------
    // 4. Initialise core and run the command loop.
    // -----------------------------------------------------------------------
    // Memory is opt-in. A memory file that exists but cannot be parsed stops
    // startup, so the next save can never overwrite the owner's data.
    cipher::PermissionPolicy memory_policy;
    for (const std::string& pattern : cfg.memory_deny) {
        memory_policy.add_blacklist_pattern(pattern);
    }
    cipher::MemoryCommands memory(cfg.memory_file, memory_policy);
    const cipher::MemoryResult memory_result = memory.open();
    if (!memory_result.is_ok()) {
        std::cerr << "CIPHER: could not load memory file '" << cfg.memory_file << "':\n";
        print_errors(memory_result.errors);
        std::cerr << "Fix or move the file, then restart CIPHER.\n";
        return 1;
    }

    // Tools are offered input after memory and before the core, like memory.
    cipher::ToolCommands tools(cfg.memory_file, cfg.filesystem_read_root, std::cin, std::cout,
                               {cfg.log_file, CONFIG_FILE}, memory_policy);

    std::unique_ptr<cipher::IAssistantBackend> backend;
    const bool preview = argc > 1 && std::string(argv[1]) == "preview";
    // the preview only needs the local model when it is the chosen agent (claude/codex skip the model load)
    if ((!preview || cfg.orchestration_agent == "local") && !make_local_backend(cfg, log, backend)) return 1;
    if (preview) return run_preview(cfg, argc, argv, backend.get());
    const std::unique_ptr<cipher::ModelToolLoop> tool_loop = make_tool_loop(cfg, backend.get(), tools);
    cipher::AskCommands ask(backend.get(), 120.0, tool_loop.get(), &memory);

    if (argc > 1 && std::string(argv[1]) == "--serve") {
        return run_serve_mode(cfg, log, backend.get(), memory);
    }

    std::unique_ptr<cipher::JobCommands> jobs;
    if (!make_job_commands(cfg, backend.get(), jobs)) return 1;
    return run_repl(cfg, log, memory, tools, jobs.get(), ask);
}
