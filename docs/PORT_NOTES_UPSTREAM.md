# Port Notes: Upstream Research Projects

Docs-only. Companion to `docs/PORT_NOTES_OPENJARVIS.md` (not repeated here). Sources are the clones and reports in `CIPHER-upstream-research/` (read-only; no code run). Every idea is a clean-room rewrite from the design: no copied code, no new dependency, no cloud call, no Rust. Credit line style: "Design inspired by X (licence); independently implemented." Licence is a note, not legal advice (ADR 23 deferred).

## 1. Already adopted (do not redo)

| Source | Licence | In CIPHER today |
|--------|---------|-----------------|
| Dodaios `safety/risk_tier.py` | MIT <=1.6.0, Apache-2.0 >=2.0.0 | `RiskTier` Safe/Monitor/Ask/Block, `ActionDescriptor`, `PermissionPolicy` Blacklist > Whitelist > Default (`include/cipher/assistant_backend.hpp`); Ask-tier exact `yes` confirmation |
| OpenClaw `context-engine/bounded-context.ts` | MIT | `ContextBudget` (`max_prompt_bytes`, `max_context_bytes`, `max_history_turns`) enforced in `ConversationHistory::build_prompt`, wired into serve mode |
| OpenClaw adapter hardening | MIT | `integrations/openclaw`: loopback hostname check, no redirects, finite timeout, bounded reads, secret scrub (`integrations/contract.py:93-97`), tools `deny ["*"]` |
| OpenVoiceOS OVOS-MSG-1 | Apache-2.0 (public spec) | `EventMessage` envelope; `integrations/ovos` mock-only bus with confidentiality notice |
| Leon REST | MIT | `integrations/leon`: pinned 1.x REST, live exec disabled |
| Tool-loop ideas (Dodaios/OpenClaw/Leon) | as above | v0.5 registry (`src/tool_registry.cpp`), v1 model tool loop (`src/model_tool_loop.cpp`: 6 rounds, exact repeat not re-run, 2 failures end turn, >4096 B output withheld) |
| OVOS voice shape | Apache-2.0 | `integrations/voice/*`: `VoiceLoop`, `EchoGuard`, barge-in, link cancel |

Rejected or reference-only (keep so): Leon progressive tool loading, OpenClaw dreaming, desktop control, messenger channels (`docs/RESET_RECOVERY.md:124`, ROADMAP research decisions). S6 cloud fallback stays design-only (`WAITING_FOR_OWNER`).

## 2. New ideas, ranked

Rank = value for voice / chat / memory / tool safety per unit of size. Size S = under ~100 lines plus a test; M = one file plus tests.

| # | Idea | Source (licence) | CIPHER target | Size | Owner decision? |
|---|------|------------------|---------------|------|-----------------|
| 1 | Exact-value secret redaction | OpenClaw `logging/secret-redaction-registry.ts` (MIT) | `integrations/contract.py` scrub + C++ logger | S | No |
| 2 | Voice stop-phrase fast path | OVOS-STOP-1 `stop-1.md` (Apache-2.0 spec) | `integrations/voice/core.py` | S | No |
| 3 | Tool-loop detectors beyond exact repeat | OpenClaw `agents/tool-loop-detection.ts` (MIT) | `src/model_tool_loop.cpp` | S | No |
| 4 | Bounded-context user notice | OpenClaw `context-engine/transcript-byte-limit.ts` (MIT) | `ConversationHistory::build_prompt`, `src/serve_mode.cpp` | S | No (wording only) |
| 5 | Shell command impact classifier | Dodaios `safety/command_impact.py` (MIT/Apache-2.0) | new `src/command_impact.cpp`, feeds `ActionDescriptor` tier | M | Yes: security boundary; only if a shell tool is ever added |
| 6 | Tool-target origin ledger (record only) | Dodaios `safety/origin.py` (MIT/Apache-2.0) | `src/model_tool_loop.cpp` audit log | M | No (no tier change) |
| 7 | Session-scoped stop in serve mode | OVOS-STOP-1 (Apache-2.0 spec) | `src/serve_mode.cpp`, `include/cipher/serve_gate.hpp` | S | No |
| 8 | Exact-operand confirmation preview | Dodaios `safety/explicit_intent.py` (MIT/Apache-2.0) | Ask-tier prompt text in `src/tool_commands.cpp` | S | Yes if used to waive `yes`; No if preview only |
| 9 | Post-turn maintenance queue | Leon `post-turn-maintenance-queue.ts` (MIT) | `src/serve_mode.cpp` after-reply memory work | M | No |
| 10 | Growth latch for compaction retry | OpenClaw `transcript-byte-limit.ts` (MIT) | future history summariser | S | No; defer until a summariser exists |

### Details

1. **Exact-value redaction.** CIPHER's scrub is regex-by-label (`bearer|token|key|password`), so a secret with no label (for example in an error body) leaks. Design: keep a bounded set of known secret values (min length 6, cap 512, newest kept) and mask every occurrence, plus the percent-encoded and JSON-escaped forms. Register values when profile config loads. Also satisfies "no tokens in tool-call logs" (`docs/RESET_RECOVERY.md:124`). Test: a value inside a URL and inside JSON is masked.
2. **Voice stop phrase.** Voice has barge-in and link cancel but no spoken "stop". Design: before forwarding an utterance, match a small normalised set ("stop", "cancel", "be quiet") as the whole utterance; on match call `tts.stop()` and `link.cancel()` and do not forward to the model. Whole-utterance match avoids "stop the music at 5" false hits. Test with the text adapters.
3. **Loop detectors.** Today only an identical repeated call is skipped. Cheap additions: ping-pong (A,B,A,B within the last ~30 calls) and no-progress (same call hash and same output digest). Hash = tool name + stable-serialised args. End the turn with a clear message at a threshold. Keep the 6-round cap as the hard backstop; skip warning/critical tiers and the global breaker.
4. **Bounded-context notice.** When `build_prompt` drops old turns the user is not told. Design: return a flag and prepend one short line ("Older history omitted this turn; resend details if needed."). Add "full history remains saved" only if true for CIPHER's store; check first.
5. **Command impact classifier.** Pure token heuristics, no shell parser: split on `| || && ; newline`, classify each leading word READ/MODIFY/DESTRUCTIVE, strip wrappers (`sudo`, `env`), `>` redirect escalates to MODIFY, unknown defaults to MODIFY, take the max severity. Cover POSIX and PowerShell aliases. Over-escalation is acceptable, under-escalation is not. CIPHER has no shell tool now; do not build until the owner approves one (no speculative architecture).
6. **Origin ledger.** Remember emails/URLs/paths seen in tool results; label a later call's target as user / known / unsourced / external in the audit log only. Log the class and producing tool, never the value. Bounded linear scan. Useful only once a tool takes an address argument; log-only keeps it safe.
7. **Session-scoped stop.** In serve mode a stop must cancel only the requesting session's in-flight turn, never another client's (OVOS scopes stop to `session_id`). Check how `serve_gate.hpp` busy/timeout identifies the session before adding.
8. **Operand preview.** Show the exact absolute path or operand in the Ask-tier prompt so `yes` confirms a visible target. The Dodaios waiver (skip confirmation when the user named the exact absolute path, fail closed on `..` or odd whitespace) is NOT recommended: it weakens the Ask rule.
9. **Maintenance queue.** One serial queue so fact extraction and memory consolidation (already proposed in `PORT_NOTES_OPENJARVIS.md`) run after the reply is sent; failures logged, not thrown. Worth it only once those features land.
10. **Growth latch.** After a failed or no-progress compaction, retry only after history grows by another threshold, so it does not re-run every turn. Defer; no summariser exists.

## 3. Skip

OpenClaw dreaming and channels; Leon progressive tool loading and skill bridge; Dodaios wiki-frontmatter memory (conflicts with the existing memory store; owner decision if revisited); OVOS pipeline/converse/fallback/intent specs and audio-in/out services (CIPHER voice is a thin loop by design); Dodaios vision telemetry; all cloud STT/TTS and hosted fallback (S6 pending owner).

## 4. Licence note

Sources: OpenClaw MIT; Leon MIT; Dodaios MIT <=1.6.0 and Apache-2.0 >=2.0.0 (bundles hermes-agent MIT, T3 Code MIT, Pierre Apache-2.0); OpenVoiceOS Apache-2.0 (specs are public); OpenJarvis Apache-2.0. All ideas are design-level and re-implemented in C++17 or the existing Python voice/adapter layer. No file is copied, so no notice change is needed; if code or test vectors are ever copied, add them to `THIRD_PARTY_NOTICES.md` with the licence text first. Unverified: the licence of each clone at the exact commit read; confirm before relying on this note.
