# CIPHER as the owner's coding agent: plan to Dec 18

Owner goal (2026-12-10): use CIPHER as the coding agent, with Codex support because the Claude subscription may end.
This file is the working checklist. Any session (or a resumed one after a usage limit) continues from the first
unchecked item. Keep it current after every merge.

## What "done" means

The governed `job` pipeline (AGENT_ROLE_CONTRACT.md) runs end to end with **Codex** as the model, on a throwaway
issue in a scratch repository:

`job new` -> `job task` -> `job step` ... -> implementation in a worktree -> PR -> QA -> CI green.

- The model only **proposes** tool calls as JSON (`{"tool":"fs.edit",...}`); CIPHER's `WorktreeTools` applies them
  inside the job worktree, under the write blacklist and step limits. Codex runs `codex exec` read-only with its
  shell and other tools off, so it never writes on its own. Letting Codex write through its own sandbox would bypass
  CIPHER's gates: that is a security-boundary change and needs the owner.
- The same run already worked with Claude (STAGE10B_RESULTS.md, PR #74). Claude and the local model stay supported.
- Merging stays with the owner (governed merge gates), as today.

## Checklist

- [x] Shared atomic file write with fsync (#152, closes audit L4).
- [x] CIPHER frontier via Codex: `frontier_transport=codex_cli`, launcher `-Frontier codex` (#153).
- [x] Codex agent for the pipeline (#155): `orchestration_agent=codex` -> `CodexToolAgent` (same JSON protocol as
      `ClaudeToolAgent`), shared `codex exec` runner in `cipher_orchestration`, fake-runner tests.
- [x] Owner runs `codex login` once (done 2026-12-12, ChatGPT login).
- [x] Live check 1 (2026-12-12): "who are you" via `frontier_transport=codex_cli` answered as CIPHER in 16.3 s.
      A minimal `codex exec` costs 11,616 input tokens (9,216 cached) and 5 output tokens.
- [x] Live check 2 (2026-12-12): job for throwaway issue #164 with `orchestration_agent=codex`. First run failed
      ("agent reply names no tool": Codex used its own tools); fixed in #165 (approval_policy=never, prompt
      forbids own tools). Second run: Codex wrote the file, QA PASS, PR #166 CI 5/5 green, closed unmerged.
      About 8 live Codex calls in total.
- [x] Refactor pass from a ranked audit, one behaviour-preserving PR each: shared `trim` (#156), rename to
      CIPHER (#157), `main()` split (#158), table-driven config (#159), memory loader split (#160), atomic
      writes for agent edits/job tasks/PR body (#161), shared `to_lower` (#162). Every source file is under 800
      lines. Left on purpose: POSIX helpers in `process_runner.cpp` (cannot be tested on Windows).
- [x] Docs: PROJECT_STATE, HANDOFF, ROADMAP, DECISIONS updated with the result (DECISIONS 31 for no-Ollama).

## Questions for the owner

1. Interactive coding mode ("edit code in this folder" from a chat, like Claude Code) is new architecture, not in
   the pipeline above. Build it after Dec 18, or not at all?
2. Codex subscription use through the CLI may be subject to OpenAI's terms, as with Claude. Confirm before live use.
3. Spend: live checks above are a handful of Codex calls. Any cap beyond the subscription?

## Resuming after an interruption

State lives in git and this file, not in a chat. To continue: pull `main`, read this checklist and
`docs/HANDOFF.md`, run `scripts/verify.ps1`, then take the first unchecked item. Open PRs are listed by
`gh pr list`. Nothing here needs an unattended run with full permissions.
