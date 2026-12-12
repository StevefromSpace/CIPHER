#include "cipher/orchestration/coding_preview.hpp"

#include "cipher/orchestration/codex_executor.hpp"
#include "cipher/orchestration/content_guard.hpp"
#include "cipher/orchestration/executable_resolver.hpp"

#include <random>
#include <sstream>
#include <stdexcept>

namespace cipher::orchestration {

namespace {

constexpr int kGitTimeoutMs = 60000;

std::string random_hex8() {
    static const char digits[] = "0123456789abcdef";
    std::random_device device;
    std::string out;
    for (int i = 0; i < 8; ++i) out += digits[device() % 16];
    return out;
}

std::string trimmed(std::string text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) text.pop_back();
    return text;
}

// Removes the throwaway worktree and branch when it goes out of scope, whatever happened in between.
class WorktreeGuard {
public:
    WorktreeGuard(ProcessRunner& runner, std::string git, std::filesystem::path repo, std::filesystem::path path,
                  std::string branch)
        : runner_(runner), git_(std::move(git)), repo_(std::move(repo)), path_(std::move(path)), branch_(std::move(branch)) {}
    ~WorktreeGuard() {
        try {
            runner_.run({git_, "-C", repo_.string(), "worktree", "remove", "--force", path_.string()}, kGitTimeoutMs);
            std::error_code ignored;
            std::filesystem::remove_all(path_, ignored);
            runner_.run({git_, "-C", repo_.string(), "worktree", "prune"}, kGitTimeoutMs);
            runner_.run({git_, "-C", repo_.string(), "branch", "-D", branch_}, kGitTimeoutMs);  // CIPHER-created branch only
        } catch (...) {
        }
    }
    WorktreeGuard(const WorktreeGuard&) = delete;
    WorktreeGuard& operator=(const WorktreeGuard&) = delete;

private:
    ProcessRunner& runner_;
    std::string git_;
    std::filesystem::path repo_, path_;
    std::string branch_;
};

PreviewResult fail(const std::string& why) {
    PreviewResult result;
    result.error = why;
    return result;
}

PreviewResult propose(const PreviewSettings& settings, ProcessRunner& runner, ToolAgent& agent,
                      const std::filesystem::path& worktree) {
    auto git = [&](std::vector<std::string> args) {
        std::vector<std::string> argv = {settings.git_executable, "-C", worktree.string(), "--no-pager"};
        argv.insert(argv.end(), args.begin(), args.end());
        return runner.run(argv, kGitTimeoutMs);
    };
    WorktreeTools tools(worktree, runner, settings.git_executable, {},
                        settings.write_policy == WritePolicy::DocsOnly ? default_docs_only_policy()
                                                                       : default_worktree_policy());
    std::vector<ToolTurn> transcript;
    std::string summary;
    bool finished = false;
    for (int i = 0; i < settings.max_steps && !finished; ++i) {
        const AgentStep step = agent.next(settings.task, transcript);
        if (step.done) {
            finished = true;
            summary = step.summary;
        } else {
            transcript.push_back({step.call, tools.call(step.call)});
        }
    }
    if (!finished) return fail("step limit reached; no diff shown");

    // `add -A` only stages inside the throwaway worktree so new files show up in the diff; there is no commit.
    if (git({"add", "-A"}).exit_code != 0) return fail("git add failed");
    const ProcessResult names = git({"diff", "--cached", "--name-only", "-z", "HEAD"});
    if (names.exit_code != 0) return fail("git diff failed");
    if (names.stdout_text.empty()) return fail("agent made no changes");
    std::string out_of_scope;
    std::istringstream list(names.stdout_text);
    for (std::string name; std::getline(list, name, '\0');)
        if (!path_in_write_scope(settings.write_policy, name)) out_of_scope += " " + name;
    if (!out_of_scope.empty()) return fail("out-of-scope paths changed, no diff shown:" + out_of_scope);
    const ProcessResult diff = git({"diff", "--cached", "--text", "HEAD"});
    if (diff.exit_code != 0) return fail("git diff failed");
    if (has_secret_marker(diff.stdout_text)) return fail("possible secret in proposed changes, no diff shown");

    PreviewResult result;
    result.ok = true;
    result.summary = summary;
    result.truncated = diff.stdout_text.size() > settings.max_diff_bytes;
    result.diff = diff.stdout_text.substr(0, settings.max_diff_bytes);
    return result;
}

}  // namespace

PreviewResult run_coding_preview(const PreviewSettings& settings, ProcessRunner& runner, ToolAgent& agent) {
    std::error_code ec;
    if (!std::filesystem::is_directory(settings.repository, ec)) return fail("not a folder: " + settings.repository.string());
    const ProcessResult inside =
        runner.run({settings.git_executable, "-C", settings.repository.string(), "rev-parse", "--is-inside-work-tree"}, kGitTimeoutMs);
    if (inside.exit_code != 0 || trimmed(inside.stdout_text) != "true")
        return fail("not a git repository: " + settings.repository.string());

    const std::string branch = "cipher-preview-" + random_hex8();
    const std::filesystem::path worktree = settings.worktree_root / branch;
    std::filesystem::create_directories(settings.worktree_root, ec);
    WorktreeGuard guard(runner, settings.git_executable, settings.repository, worktree, branch);
    const ProcessResult added = runner.run(
        {settings.git_executable, "-C", settings.repository.string(), "worktree", "add", "-q", "-b", branch, worktree.string(), "HEAD"},
        kGitTimeoutMs);
    if (added.exit_code != 0) return fail("could not create the throwaway worktree (does the repo have a commit?): " + trimmed(added.stderr_text));
    try {
        return propose(settings, runner, agent, worktree);
    } catch (const std::exception& error) {
        return fail(std::string("agent error: ") + error.what());
    }
}

std::unique_ptr<ToolAgent> make_preview_agent(const std::string& agent, const std::string& model,
                                              const std::string& max_budget_usd, ProcessRunner& runner,
                                              IAssistantBackend* local) {
    if (agent == "local") {
        if (!local) throw std::runtime_error("orchestration_agent=local has no backend");
        return std::make_unique<LocalToolAgent>(*local, 120.0, 3900);
    }
    if (agent == "codex") {
        const std::string exe = find_codex_executable();
        if (exe.empty()) throw std::runtime_error("orchestration_agent=codex: codex executable not found");
        return std::make_unique<CodexToolAgent>(runner, exe, model, std::filesystem::temp_directory_path().string(), 180000);
    }
    return std::make_unique<ClaudeToolAgent>(runner, resolve_executable_on_path("claude"), model, max_budget_usd, 180000);
}

std::string format_preview(const PreviewResult& result) {
    if (!result.ok) return "Preview failed: " + result.error + "\nNothing was changed in your folder.";
    std::string out = result.diff;
    if (!out.empty() && out.back() != '\n') out += '\n';
    if (result.truncated) out += "[diff truncated]\n";
    out += "Summary: " + (result.summary.empty() ? std::string("(none)") : result.summary) +
           "\nPreview only: nothing was committed or pushed, and your folder is untouched.";
    return out;
}

}  // namespace cipher::orchestration
