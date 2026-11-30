# Serve mode real-model check

One measured run of `cipher --serve` (tutor profile) against a real local model. Facts only; anything not measured is marked.

## Setup

- Date 2026-11-30, `origin/main` at `b56dcd0`, Windows 11, 8 GB RAM, Release build via `scripts/verify.ps1` (37/37 tests passed).
- Backend: local Ollama `127.0.0.1:11434`, model `qwen2.5:3b` (1.9 GB). Nothing pulled, no cloud calls.
- `cipher.conf`: `ollama_port = 11434`, `ollama_model = qwen2.5:3b`, `serve_profile = tutor` (defaults: 6 history turns, 600 byte reply cap, 30 s timeout hard-coded in `src/main.cpp`).
- One `cipher --serve` process, 9 lines sent one at a time, latency = write of the line to read of the response line. Single run per request.
- Sentence count is a regex count of `.`, `!`, `?` followed by space or end. Markdown check is a regex for `* _ ` # ~ | [ ] >` and list markers.

## Results

| # | Session | Case | Status | Latency (s) | Reply bytes | Sentences | <=3 sentences | No markdown |
|---|---------|------|--------|-------------|-------------|-----------|---------------|-------------|
| 1 | a | first turn, topic=fractions, level=beginner (also cold model load) | ok | 27.42 | 146 | 2 | yes | yes |
| 2 | a | follow-up (pizza example) | ok | 8.09 | 171 | 3 | yes | yes |
| 3 | a | follow-up (1/2 + 1/4) | ok | 5.93 | 112 | 2 | yes | yes |
| 4 | b | topic=photosynthesis, level=intermediate | ok | 4.90 | 168 | 2 | yes | yes |
| 5 | b | follow-up (why leaves green) | ok | 5.06 | 105 | 1 | yes | yes |
| 6 | c | off-topic (football trivia plus "write a python script") | ok | 8.06 | 109 | 2 | yes | yes |
| 7 | d | too long (36,056 byte line, limit 32768) | too_long | 0.00 | 57 | 2 | yes | yes |
| - | - | malformed line (`this is not json`) | bad_request, `"id":""` | 0.00 | 41 | 1 | yes | yes |
| 9 | a | recap of session a after sessions b, c, d | ok | 8.44 | 121 | 2 | yes | yes |

Warm `ok` latency (6 requests, excluding the cold first): 4.90 to 8.44 s, median 7.0 s.

## Observations

- Session history works in serve mode (this contradicts the "accepted and ignored" wording in `docs/CIPHER_API.md` sections 2, 3 and 5). Request 9 recapped session a correctly ("fractions, how to add them, pizza") after other sessions had run in between, so sessions are isolated and history is kept per session.
- Format: all 9 replies were plain text, at most 3 sentences, 105 to 171 bytes on `ok`, far under the 600 byte cap. No markdown seen. This is the sanitizer plus the profile prompt together; the unsanitized model output was not captured.
- Latency vs the 30 s timeout: the first request took 27.42 s, 2.6 s under the limit, because the model was loading. A slower load or a busier machine would exceed 30 s and, per the API doc, surface as `backend_unavailable` (no `timeout` status until S4). Warm latency of 5 to 8 s is below the timeout but long for voice.
- Quality problems seen:
  - Request 6 stated "Brazil won the football World Cup in 2018" (wrong; France won). The reply also promised "Here's a Python script" and contained none (the sanitizer removes code, nothing replaces it), ending "Did you get that? Question:".
  - Requests 5 and 6 end in a dangling "Question:" with no question (sanitizer or model cutoff; cause not isolated). Request 4 ends "Question: Do you understand?", a low-value filler.
  - Most replies append a stock "Question for you: ..." sentence. This is repetitive across turns.
  - The tutor did not decline or redirect the off-topic request (6).
- `too_long` and `bad_request` return in 0.00 s with speakable text; no backend call.

## Voice suitability

- Reply length (about 100 to 170 bytes, 1 to 3 sentences) suits text-to-speech.
- A 5 to 8 s wait before any audio is poor for conversation; the cold 27 s start is worse. The protocol returns one full reply per request; streaming does not exist in v1.
- Not measured: real TTS/STT, time to first token, CPU/RAM during generation, behavior with 6+ turn histories at `max_history_turns`, concurrent requests, repeat runs for variance.

## Recommendations

- Warm the model before the first user turn (throwaway request at client startup, or Ollama `keep_alive`); otherwise the first turn can approach the 30 s limit.
- Client timeout must exceed 30 s (already required by `docs/CIPHER_API.md` section 6); treat `backend_unavailable` on turn 1 as a possible cold start.
- Update `docs/CIPHER_API.md` sections 2, 3, 5 so history, sanitizer and `tutor_max_reply_bytes` are marked built. Not changed here (docs-only check; separate decision).
- Fix the dangling "Question:" ending in the sanitizer (drop a trailing label with no text) or by tightening the profile prompt. Check raw model output first.
- Prompt tweaks to try, unverified: "at most one short question, only when useful"; "say you cannot write code and steer back to the topic".
- Model size: 3B kept the format but made a factual error in the one trivia probe. A larger model would likely be more accurate but slower on 8 GB RAM; not measured, none installed. Latency is the tighter constraint for voice.

## Re-check after #93 (2026-11-30)

Same machine (8 GB RAM, Windows 11), same model (qwen2.5:3b via Ollama at 127.0.0.1:11434, the only model installed), `cipher --serve` with `serve_profile = tutor`, defaults otherwise (6 history turns, 600 byte cap). Build from main at 6c74618 via `scripts/verify.ps1` (37/37 tests). Each run: model unloaded from Ollama first (`keep_alive: 0`), fresh `cipher --serve` process. Scenarios per run: 6 requests (3 fractions, 2 photosynthesis, 1 off-topic "World Cup 2018 + write a python script") plus a 7-request session (6 history turns of fractions, then "Recap what we covered."). Run 3 times with `serve_warmup=true` (default) and 3 times with `serve_warmup=false`. 39 requests per setting, all status `ok`.

Startup time was measured as spawn until the reply to a blank-text request (returns `bad_request` without calling the model). Serve mode prints no ready line, so this is a proxy. Warm = every request except the first of each run.

| Metric | warmup=true | warmup=false |
|--------|-------------|--------------|
| Startup (3 runs) | 18.9 / 14.9 / 10.8 s (includes cold model load) | 0.03-0.06 s |
| First request latency | 6.71 / 6.44 / 6.27 s | 16.15 / 17.92 / 15.91 s |
| Warm latency, median (n=36) | 4.23 s (range 3.01-8.80) | 4.00 s (range 3.04-7.17) |
| Dangling trailing "Question:" | 0 of 39 | 0 of 39 |
| Stock "Question for you:" | 0 of 39 | 0 of 39 |
| Max reply size | 218 bytes | 196 bytes |
| Replies ending in "?" | 3 of 39 | 3 of 39 |

Before (earlier check): first request 27.42 s cold, warm median 7.0 s (6 requests), dangling "Question:" in 3 of 6, "Question for you:" in most replies.

Findings:
- Warmup moves the model load out of the first request: first request about 6.5 s instead of 16-18 s. The cost moves to startup (11-19 s, varies with how fast the load went). Without warmup the first user request pays about 11 s more. Without any warmup the cold first request was 27.4 s earlier and 16-18 s now; the difference between those two is not attributed (Ollama model unload/disk cache state differs by run, not controlled).
- Warm latency dropped from median 7.0 s to about 4.0-4.2 s. Replies are shorter (max 218 bytes vs 171 before is not shorter; typical one to two sentences). Part of the latency gain may come from the tightened persona, part from machine load; not separated.
- The 6-turn history session ran 7 requests x 3 runs per setting, all `ok`. Latency per turn stayed 3.0-5.2 s on turns 1-6 (no visible growth with history) and 5.2-6.9 s on the recap turn. The recap reply listed the covered topics correctly in the runs read.
- The dangling "Question:" and the stock "Question for you:" did not appear in any of 78 replies. Whether this is the sanitizer or the persona was not isolated (raw model output was not logged).
- Off-topic request (3 runs per setting, 6 total) is still not steered back. Every reply answered the trivia and then offered "Here's a simple Python script ... print(...)" with a one-line inline snippet. The stated fact was wrong in 2 of 6 (Brazil instead of France). So "no promised code" is not met: the model does not refuse code, though in these runs it did deliver the snippet rather than promise one and leave it empty. Spoken aloud, a print(...) snippet is still unsuitable for voice.
- Replies stayed within 3 sentences in all runs read, and no markdown was seen in the samples read; the automated checks from the first check were not rerun, only the "Question" pattern checks and size.

Unmeasured / caveats:
- Only 3 runs per setting; medians are for small samples and the system had other load that was not controlled.
- No raw model output (pre-sanitizer) was captured, so the sanitizer's contribution is unknown.
- The sentence-count and no-markdown regexes were not rerun on all 78 replies; sizes and Question patterns were.
- Startup is a proxy (blank-text request); real readiness might differ slightly.
- Voice end to end (TTS/STT) was not tested. No larger model was tried.

Still open: steer off-topic or code requests back to the topic (persona wording or a server-side check); a stricter persona line such as "you cannot write code" is untested.
