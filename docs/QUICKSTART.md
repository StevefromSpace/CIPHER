# CIPHER quickstart (frontier-optional, DECISIONS 28)

Runs `cipher --serve` with the local `claude` or `codex` CLI as the frontier model, or fully local when neither is installed. No key, no proxy, no new dependency.

## One command

```
scripts\cipher.bat            # voice, push-to-talk off, piper voice if present
scripts\cipher.bat -Wake      # press Enter, then speak
scripts\cipher.bat -TextMode  # typed input, printed replies, no audio
```

Options: `-BuildDir <dir>` (default `%LOCALAPPDATA%\cipher-build-final`), `-SttModel` (default `small.en`), `-Frontier auto|claude|codex` (default `auto`: claude if on PATH, else codex, else none; only used when the preset is created). With neither CLI on PATH the new preset has `router=off`, so it needs a `.gguf` model in the models folder. The script creates `%USERPROFILE%\cipher-home\cipher.conf` from the preset below if missing, uses `%USERPROFILE%\cipher-home\voices\en_US-lessac-medium.onnx` (Piper) when present, else Windows SAPI. Replies are printed as `CIPHER: <text>` as well as spoken. The frontier persona is CIPHER (short spoken sentences, never names the model). Not verified on live audio hardware.

## Config (`cipher.conf` in the folder you run from)

```
llama_model_path=C:/Users/you/models/qwen2.5-3b-instruct-q4_k_m.gguf
serve_profile=assistant
router=on
frontier_transport=claude_cli
frontier_model=haiku
notes_dir=C:/Users/you/cipher-home/notes
```

Codex instead of Claude: install it (`npm i -g @openai/codex`), run `codex login` once, and use `frontier_transport=codex_cli` (drop `frontier_model` to use the Codex default). CIPHER runs `codex exec` read-only with the shell and other tools disabled, no user config and no session files, from the temp folder. It finds the npm install on its own even though the npm `codex.cmd` shim is not launchable without a shell. Fake-runner tests only until a logged-in live call is checked.

If the local model is not running, the frontier answers everything (except `local_only` requests, which never leave the machine).

Local model (recommended): download `qwen2.5-3b-instruct-q4_k_m.gguf` (Qwen2.5-3B-Instruct Q4_K_M, about 2.1 GB) from the official Hugging Face repo `Qwen/Qwen2.5-3B-Instruct-GGUF`, put it in `<cipher home>\models\` (the launcher preset picks the first `*.gguf` there) or set `llama_model_path=` to its path. The llama.cpp backend is built by default; `powershell -NoProfile -File scripts/verify.ps1 -NoLlama` skips it. Ollama is no longer supported: `ollama_port` or `ollama_model` makes CIPHER refuse to start. Frontier-only mode (router=on, no `llama_model_path`) needs no local model.

## Try it

```
printf '{"id":"1","session":"s","text":"hello, who are you?"}\n' | cipher --serve
```

Expected: `{"id":"1","source":"frontier","status":"ok","text":"..."}`. Verified live on 2026-12-08.

## What you can say (abilities, on by default in the launcher preset)

Handled locally, no model call, `cipher_abilities=on`:

- "what time is it" / "what's the date"
- "remember that <fact>", "what do you remember about <word>", "forget <word>" (stored in `memory.txt`; `memory_deny=share *` keeps memories off the frontier)
- "take a note <text>", "read my notes about <word>" (notes folder, secrets redacted)
- "system status", "how much memory", "battery", "disk space" (read-only numbers)
- "remind me in 10 minutes to <thing>", "list reminders" (file `reminders.txt`; the voice loop polls and speaks due ones)
- "search for <x>", "look up <x>" (off until you set `web_search_url`; your query goes to that host; Windows only)
- "open <name>" (only names listed in your `apps.txt`, one `name = target` per line; unknown names are refused)
- "read file <name>" (read-only, only inside `%USERPROFILE%\cipher-home\files`, 64 KiB cap)

Anything else goes to the model. Commands match fixed starting phrases, so rephrase if it falls through to the model. It cannot run commands, write files, browse, or control the computer. These are not built and need an owner permission design.

## Coding preview (CLI only)

`cipher preview <folder> "<task>"` lets the `orchestration_agent` (claude, codex or local) propose edits in a throwaway `git worktree`, prints the diff (64 KiB cap) and a summary, then deletes the worktree and its `cipher-preview-*` branch. It never commits, never pushes, and never touches your checkout; secret and protected-path guards apply. `<folder>` must be inside a git repo with at least one commit. `claude` and `codex` calls cost money and need owner approval; `local` is free (docs and `*.md` edits only). Not verified against a live agent.

## Cost and limits

- Lean CLI flags are always passed. Measured: default call 86K tokens, $0.69; lean call on haiku 7.7K tokens, $0.0015.
- Caps (defaults): 20 requests/session, 100/day, 40000/200000 bytes. Logs hold byte counts only, never prompt or reply.
- Each CIPHER run is a new session. The day caps survive restarts only with `frontier_usage_file` set (the launcher preset sets `frontier_usage.txt`). If that file is damaged, CIPHER refuses frontier calls: delete it to reset the day count.
- Owner must confirm that using a subscription plan through the CLI is allowed by the provider's terms.

## Other pieces

Dashboard: `python -m integrations.dashboard.server --cipher <cipher.exe> --config <cipher.conf> --port 0`. Notes: REPL `note <text>`. Voice: see One command above and `docs/VOICE_SETUP.md`.
