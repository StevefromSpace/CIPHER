# Jarvis quickstart (frontier-optional, DECISIONS 28)

Runs `cipher --serve` with the local `claude` CLI as the frontier model. No key, no proxy, no new dependency.

## Config (`cipher.conf` in the folder you run from)

```
ollama_port=11434
ollama_model=qwen2.5:3b
serve_profile=assistant
router=on
frontier_transport=claude_cli
frontier_model=haiku
notes_dir=C:/Users/you/cipher-jarvis/notes
```

If the local model is not running, the frontier answers everything (except `local_only` requests, which never leave the machine).

## Try it

```
printf '{"id":"1","session":"s","text":"hello, who are you?"}\n' | cipher --serve
```

Expected: `{"id":"1","source":"frontier","status":"ok","text":"..."}`. Verified live on 2026-12-08.

## Cost and limits

- Lean CLI flags are always passed. Measured: default call 86K tokens, $0.69; lean call on haiku 7.7K tokens, $0.0015.
- Caps (defaults): 20 requests/session, 100/day, 40000/200000 bytes. Logs hold byte counts only, never prompt or reply.
- Owner must confirm that using a subscription plan through the CLI is allowed by the provider's terms.

## Other pieces

Dashboard: `python -m integrations.dashboard.server --cipher <cipher.exe> --config <cipher.conf> --port 0`. Notes: REPL `note <text>`. Voice is on hold.
