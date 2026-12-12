#ifndef CIPHER_ORCHESTRATION_CODING_PREVIEW_HPP
#define CIPHER_ORCHESTRATION_CODING_PREVIEW_HPP

#include "cipher/orchestration/implementation_executor.hpp"
#include "cipher/orchestration/local_tool_agent.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>

namespace cipher::orchestration {

struct PreviewSettings {
    std::string git_executable;                 // absolute path
    std::filesystem::path repository;           // any folder inside the owner's git repository (never edited)
    std::filesystem::path worktree_root;        // temp folder holding the throwaway worktree
    std::string task;
    int max_steps = 20;
    WritePolicy write_policy = WritePolicy::Default;
    std::size_t max_diff_bytes = 64 * 1024;
};

struct PreviewResult {
    bool ok = false;
    std::string error;      // when !ok
    std::string summary;    // the agent's own summary
    std::string diff;       // capped at max_diff_bytes
    bool truncated = false;
};

// DECISIONS 33: lets `agent` propose edits in a throwaway `git worktree` on a cipher-preview-<hex> branch, then
// returns the diff against HEAD. It never commits, pushes or calls gh, and never touches `repository`'s own checkout.
// The worktree and branch are removed before returning, also on errors. Edits get the same scope and secret guards as
// the implementation executor; on a violation no diff is returned.
PreviewResult run_coding_preview(const PreviewSettings& settings, ProcessRunner& runner, ToolAgent& agent);

// Same agent choice as ImplementationRig: "claude" (paid), "codex" (paid), "local" (free, needs `local`).
// Throws when the chosen CLI is missing. Local runs should use WritePolicy::DocsOnly.
std::unique_ptr<ToolAgent> make_preview_agent(const std::string& agent, const std::string& model,
                                              const std::string& max_budget_usd, ProcessRunner& runner,
                                              IAssistantBackend* local);

// Human-readable output for the CLI.
std::string format_preview(const PreviewResult& result);

}  // namespace cipher::orchestration

#endif  // CIPHER_ORCHESTRATION_CODING_PREVIEW_HPP
