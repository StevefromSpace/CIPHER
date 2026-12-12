// Coding preview (DECISIONS 33): real git in a temp repo, scripted (non-paid) agent. Proves the owner's checkout is
// untouched, nothing is committed or pushed, and the throwaway worktree/branch are always removed.

#include "cipher/orchestration/coding_preview.hpp"
#include "cipher/orchestration/executable_resolver.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace cipher::orchestration;
namespace fs = std::filesystem;

int failures = 0;
void check(bool ok, const char* what) {
    std::cout << (ok ? "PASS: " : "FAIL: ") << what << "\n";
    if (!ok) ++failures;
}
bool has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// Real processes, and a record of every argv so the test can prove no commit/push/gh call was made.
class RecordingRunner final : public ProcessRunner {
public:
    std::vector<std::string> flat;
    SystemProcessRunner real{1 << 20};
    ProcessResult run(const std::vector<std::string>& argv, int timeout_ms) override {
        std::string line;
        for (const auto& a : argv) line += a + " ";
        flat.push_back(line);
        return real.run(argv, timeout_ms);
    }
    bool saw(const std::string& part) const {
        for (const auto& l : flat) if (has(l, part)) return true;
        return false;
    }
};

class ScriptedAgent final : public ToolAgent {
public:
    std::vector<AgentStep> steps;
    bool throws = false;
    std::size_t at = 0;
    AgentStep next(const std::string&, const std::vector<ToolTurn>&) override {
        if (throws) throw std::runtime_error("boom");
        return steps.at(at++);
    }
};

AgentStep write_step(const std::string& path, const std::string& content) {
    AgentStep s;
    s.call.tool = "fs.write";
    s.call.path = path;
    s.call.content = content;
    return s;
}
AgentStep done_step(const std::string& summary) {
    AgentStep s;
    s.done = true;
    s.summary = summary;
    return s;
}

std::string git_out(const std::string& git, const fs::path& repo, std::vector<std::string> args) {
    SystemProcessRunner runner(1 << 20);
    std::vector<std::string> argv = {git, "-C", repo.string()};
    argv.insert(argv.end(), args.begin(), args.end());
    return runner.run(argv, 30000).stdout_text;
}

struct Fixture {
    std::string git = resolve_executable_on_path("git");
    fs::path base, repo;
    Fixture(const std::string& name) {
        base = fs::temp_directory_path() / ("cipher preview test " + name + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        repo = base / "repo";
        fs::create_directories(repo);
        std::ofstream(repo / "a.txt") << "one\n";
        git_out(git, repo, {"init", "-q"});
        git_out(git, repo, {"add", "."});
        git_out(git, repo, {"-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "-m", "init"});
    }
    PreviewSettings settings() const {
        PreviewSettings s;
        s.git_executable = git;
        s.repository = repo;
        s.worktree_root = base / "wt";
        s.task = "add b";
        return s;
    }
    std::string state() const { return git_out(git, repo, {"rev-parse", "HEAD"}) + git_out(git, repo, {"status", "--porcelain"}); }
    // The throwaway branch and worktree are gone.
    bool clean() const {
        return git_out(git, repo, {"branch", "--list", "cipher-preview-*"}).empty() &&
               git_out(git, repo, {"worktree", "list", "--porcelain"}).find("cipher-preview-") == std::string::npos &&
               (!fs::exists(base / "wt") || fs::is_empty(base / "wt"));
    }
};

void test_happy_path() {
    Fixture f("happy");
    const std::string before = f.state();
    RecordingRunner runner;
    ScriptedAgent agent;
    agent.steps = {write_step("b.txt", "hello\n"), done_step("added b")};
    const PreviewResult r = run_coding_preview(f.settings(), runner, agent);
    check(r.ok && has(r.diff, "b.txt") && has(r.diff, "+hello") && r.summary == "added b", "preview: diff shows the proposed file");
    check(has(format_preview(r), "nothing was committed"), "preview: output says it is a preview");
    check(f.state() == before && !fs::exists(f.repo / "b.txt"), "preview: owner's checkout untouched (HEAD, status, files)");
    check(!runner.saw(" commit") && !runner.saw(" push") && !runner.saw("gh "), "preview: no commit, push or gh call was made");
    check(git_out(f.git, f.repo, {"rev-list", "--count", "--all"}) == "1\n", "preview: no new commit anywhere");
    check(f.clean(), "preview: worktree and branch removed");
}

void test_refusals_and_cleanup() {
    Fixture f("refuse");
    RecordingRunner runner;
    ScriptedAgent agent;
    const fs::path plain = f.base / "plain";
    fs::create_directories(plain);
    PreviewSettings s = f.settings();
    s.repository = plain;
    const PreviewResult not_git = run_coding_preview(s, runner, agent);
    check(!not_git.ok && has(not_git.error, "not a git repository") && !runner.saw("worktree add"), "preview: non-git folder refused before any worktree");
    s.repository = f.base / "missing";
    check(!run_coding_preview(s, runner, agent).ok, "preview: missing folder refused");

    agent.throws = true;
    const PreviewResult thrown = run_coding_preview(f.settings(), runner, agent);
    check(!thrown.ok && has(thrown.error, "boom") && f.clean(), "preview: agent exception is reported and the worktree is removed");

    ScriptedAgent idle;
    idle.steps = {done_step("nothing")};
    const PreviewResult none = run_coding_preview(f.settings(), runner, idle);
    check(!none.ok && has(none.error, "no changes") && f.clean(), "preview: no edits is a failure, cleaned up");
}

void test_guards_and_cap() {
    Fixture f("guards");
    RecordingRunner runner;
    ScriptedAgent secret;
    secret.steps = {write_step("k.txt", "key gho_" + std::string(36, 'A') + "\n"), done_step("x")};
    const PreviewResult r = run_coding_preview(f.settings(), runner, secret);
    check(!r.ok && r.diff.empty() && has(r.error, "secret") && f.clean(), "preview: secret in the proposal blocks the diff");

    ScriptedAgent scope;
    scope.steps = {write_step(".github/workflows/x.yml", "a\n"), write_step("docs/ok.md", "ok\n"), done_step("x")};
    PreviewSettings s = f.settings();
    const PreviewResult protected_path = run_coding_preview(s, runner, scope);
    check(!has(protected_path.diff, ".github") && f.clean(), "preview: protected paths never reach the diff");

    ScriptedAgent big;
    big.steps = {write_step("big.txt", std::string(5000, 'x') + "\n"), done_step("big")};
    s.max_diff_bytes = 500;
    const PreviewResult capped = run_coding_preview(s, runner, big);
    check(capped.ok && capped.truncated && capped.diff.size() == 500 && has(format_preview(capped), "[diff truncated]"),
          "preview: long diff is capped and says so");

    ScriptedAgent docs;
    docs.steps = {write_step("b.txt", "x\n"), done_step("x")};
    s.write_policy = WritePolicy::DocsOnly;
    const PreviewResult scoped = run_coding_preview(s, runner, docs);
    check(!scoped.ok && !has(scoped.diff, "b.txt") && f.clean(), "preview: docs-only (local agent) policy keeps code files out");
}

}  // namespace

int main() {
    test_happy_path();
    test_refusals_and_cleanup();
    test_guards_and_cap();
    return failures == 0 ? 0 : 1;
}
