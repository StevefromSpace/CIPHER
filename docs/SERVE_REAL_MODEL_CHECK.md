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
