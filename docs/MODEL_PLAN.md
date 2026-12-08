# CIPHER-1 Model Plan (DRAFT, awaiting owner approval)

Status: proposal, 2026-12-03. Nothing here is built or measured yet. Facts marked **[verify]** come from web summaries (several are SEO blogs) and must be checked against the primary model card or license file before they are relied on. Items marked **[measure]** need a run on the owner's laptop.

> **Revision (2026-12-03, owner direction):** the owner wants CIPHER-1 built **from scratch**: own architecture code, own tokenizer, own training run, own data for CIPHER's jobs. Section 8 is now the main track. Sections 5-6 (fine-tuning an open model) are kept only as the **baseline and fallback** that CIPHER-1 must be compared against, because it tells the owner honestly what from-scratch buys and costs.

## 1. Goal and what "efficient" means

CIPHER-1 is a small fine-tuned model that runs through CIPHER's existing backends (`LlamaCppBackend`, ADR 21, or Ollama), CPU only, no cloud at runtime. It must be good at four jobs: tutor replies, `TOOL_CALL:` lines (ADR 24 format), answers about one owner-shared memory entry (ADR 20), and short voice answers.

"Most efficient" is made testable as one number: **eval score per second and per GB on the owner's laptop**. A claim of a "world record" cannot be tested without an agreed public benchmark and a rival to beat, so it is not a project target. If the owner later wants a public claim, the honest form is "CIPHER-1 scores X% on the published CIPHER-Eval at Y tokens/s on a 7 GB-RAM Ryzen 5 laptop", with the eval and weights released.

## 2. Hardware (measured with PowerShell today)

AMD Ryzen 5 7530U (6 cores / 12 threads), **7.4 GB RAM**, integrated Radeon, no discrete GPU.

Consequences:
- CPU decoding is memory-bandwidth bound. Speed scales with file size, so a 4B model at Q4 (~2.5-3 GB) decodes roughly 2x slower than a 2B model at Q4 (~1.5 GB). Exact tokens/s: **[measure]**.
- With Windows, the browser and CIPHER running, about 4-5 GB is free. A 4B Q4 model plus a 4096-token KV cache fits but leaves little headroom; 3B and below is comfortable.
- "About 3 s per reply" needs a definition. Proposed: **first token within 3 s, and a 40-token voice answer finished within 6 s, tutor replies streamed**. Owner to confirm (section 9).

## 3. Language choice (Rust vs C++)

Neither is used for building the model. Fine-tuning is Python (PyTorch/Transformers/PEFT), because the whole training ecosystem and free GPU notebooks assume it. Runtime inference is llama.cpp, which is already C++ and already inside CIPHER. Rust would not make inference faster: the time is spent in llama.cpp's quantized matrix kernels, not in glue code. ADR 2 and ADR 27 already keep CIPHER in C++17. Rust stays optional for a future small component behind a C ABI, with its own ADR. The training folder is a separate Python project and does not touch the CIPHER repo.

## 4. "Split work across loads": what is realistic

Real, proven ways to do more with less, in order of payoff for this laptop:
1. **Do not use the model when code can answer.** `time.now`, `system.info`, memory lookup and tool dispatch are already deterministic CIPHER code. A router (plain C++ rules first) sends only language work to the model.
2. **Narrow fine-tune** so a 2-4B model matches a larger general model on these four jobs only.
3. **Short outputs and a small prompt.** Latency is dominated by tokens generated; fine-tune the model to be brief.
4. **Quantization** (Q4_K_M, maybe Q5 for the tool-call path) and KV-cache reuse.
5. **Speculative decoding** with a tiny draft model (e.g. 0.5B) in llama.cpp: possible speedup, **[measure]**; CIPHER's in-process backend would need new code, so this is a later experiment.
6. **Mixture-of-experts**: gives quality per *active* parameter, but all experts must sit in RAM (7.4 GB), and MoE fine-tuning on free GPUs is harder. Not a first choice. Training our own MoE or router network from scratch is research track only (section 8).

## 5. Base model candidates (licenses and fit)

| Model | Size | License | Notes |
|---|---|---|---|
| Qwen3.5-2B / 4B | 2B / 4B | Apache 2.0 [verify] | Released 2026-03-02. Hybrid Gated DeltaNet + attention (arch `qwen35`). Reported BFCL-V4: 2B 43.6, 4B 50.3 [verify]. **Needs a recent llama.cpp; CIPHER pins v0.7.0, so support is unverified.** |
| Qwen3-4B-Instruct-2507 | 4B | Apache 2.0 [verify] | Mature llama.cpp/Ollama support, Q4 ~2.5 GB. Above the 3B target. Listed as superseded by a benchmark site. |
| Gemma 4 E2B / E4B | ~2B / ~4B | Apache 2.0 [verify] | Released 2026-04-02. Gemma 3 is under the custom Gemma Terms of Use (flow-down restrictions); Gemma 4 is not. Runtime support in pinned llama.cpp unverified. |
| Gemma 3 4B | 4B | Gemma Terms of Use | Custom terms: use restrictions must be passed on to anyone who gets a derivative. Avoid unless it wins clearly. |
| Phi-4-mini-instruct | 3.8B | MIT [verify] | Native function-calling format; low runtime risk. |
| Llama 3.2 3B | 3B | Llama 3.2 Community License | Gated download, attribution/naming conditions, 700M-MAU clause. Fine for personal use, worst fit for later release. |

**Recommendation (to be confirmed by the baseline, not by me):** shortlist **Qwen3.5-2B** (meets the 3B cap, fastest) and **Qwen3-4B-Instruct-2507** (safest runtime, higher ceiling) as fine-tune bases, and keep Phi-4-mini and Gemma 4 E2B as baseline comparators. Choose the base by measured score per second on CIPHER-Eval, not by public leaderboards. First task: load each candidate's Q4 GGUF in the pinned llama.cpp; any model it cannot load is either run via Ollama or waits for an llama.cpp bump (a separate owner-approved change to CMake, not part of this plan).

Existing evidence: ADR 25 recorded `qwen2.5:3b` failing the local executor 3 of 3 times (non-JSON replies). A model that has never seen the `TOOL_CALL:` format will likely fail it too, which is why tool calling is a fine-tune target.

## 6. Plan (phases, each with a gate)

**P0. Setup (no GPU, no cost).** Create `C:\Users\Johan Joseph\Documents\CIPHER\cipher-1-training\` (own git repo, Python, never imported by CIPHER). Record license files of every model used.

**P1. Eval set (~200 prompts, deterministic checks).** Written by hand and by templates, owner reviews. Held out forever: never used for training, never shown to a teacher.
- Tool calls (~50): exact `TOOL_CALL: <tool> <arg>` line, only the five offered tools (`time.now`, `system.info`, `filesystem.read`, `filesystem.list`, `memory.search`), refuse/ignore non-offered tools, argument <= 1024 bytes. Pass/fail by regex and exact tool id.
- Memory recall (~40): one shared entry in the prompt; answer must contain the fact, and must say "not in the entry" when it is absent (anti-hallucination).
- Tutor (~60): rubric checks (contains required concept, no false claim from a keyword blacklist, length cap, asks a follow-up when required). Deterministic where possible; a judge model only if it is a local open model.
- Voice (~30): <= 40 words, no markdown/lists/emoji, one idea.
- Plus a latency and RAM column recorded per run on the laptop.
Gate: owner reviews the 200 prompts and the pass rules.

**P2. Baselines.** Run the shortlist plus Phi-4-mini and Llama 3.2 3B (Q4_K_M) on the eval, on the laptop, through the same backend CIPHER uses. Output: one table of pass rate by job, tokens/s, RAM, first-token latency. Gate: pick base model(s) and the "must beat" bar. Cost: $0.

**P3. Data.** Target 3-10k examples, mixed from: (a) templates built from CIPHER's real tool/permission rules, (b) a **local open-weight teacher** (Apache/MIT, e.g. a larger Qwen or Gemma 4 model run on free Kaggle/Colab, no API) generating tutor and voice replies, (c) owner-written seed examples. Filter by the same deterministic checks, dedupe, and remove anything near-matching the eval set.
- **Do not use Claude, OpenAI or Gemini outputs as training data.** Anthropic's terms prohibit using outputs to train competing models and the wording on other training is broader [verify against the current terms]; the other providers have similar clauses. This includes me as the assistant writing this plan: I should not bulk-generate the training set. Hand-reviewing and fixing examples is fine.
- No real owner memory, files or conversations go in the dataset or to any notebook without explicit approval. Synthetic memory entries only.
Gate: owner reviews a 100-example sample.

**P4. Fine-tune (LoRA/QLoRA).** Free Kaggle or Colab GPU. Kaggle: about 30 GPU-hours/week on a T4 pair, 12 h sessions, phone-verified account; reports that the P100 was retired in Sep 2026 conflict, check the accelerator menu [verify]. Colab free: one T4, no published quota, 90-minute idle disconnect, throttling after heavy use. A 2B-4B QLoRA run on a few thousand short examples fits one T4 (16 GB); T4 has no bf16, so use fp16. Trainer libraries (PEFT/TRL, optionally Unsloth) live only in the training repo. Uploading the dataset to Kaggle/Colab is an upload to a third party: approval needed (synthetic data only, so low risk). Track every run: base, data hash, hyperparameters, eval score.

**P5. Quantize and test in CIPHER.** Merge LoRA, convert to GGUF with llama.cpp's converter, quantize to Q4_K_M (try Q5_K_M and `imatrix` for the tool-call path), re-run CIPHER-Eval through the real backend, then manual `ask` and tool-loop checks in CIPHER. Keep CIPHER-1 only if it beats the P2 baseline on the weighted pass rate with no regression on tool-call safety, and meets the latency bar. Otherwise record the result and keep the baseline, as ADR 25 did.

**P6. Release record.** Add model card (base, license, data sources, eval table). Weights inherit the base model's license (Apache 2.0 notice, or Gemma/Llama terms if those are used). CIPHER's own no-license status (ADR 23) is unaffected.

## 7. Cost and approvals

Everything above is $0: local CPU, free Kaggle/Colab, open models. **Ask the owner before:** any paid tier (Colab Pro, cloud GPU), any paid or live API call (also needed for any "strong model" teacher that is not open-weight), uploading any owner data, changing the pinned llama.cpp, adding anything to the CIPHER repo, or publishing weights.

## 8. Main track: CIPHER-1 from scratch (owner direction)

**Honest expectation.** A 50-150M model trained from random weights on free GPUs will not match Qwen/Gemma/Phi at general knowledge, reasoning or tutoring. It can be very good at **narrow, format-heavy jobs** (the `TOOL_CALL:` line, short voice answers, answering from one memory entry) if the data is built for them, and it will be extremely fast on the laptop (a 100M model at Q8 is ~100 MB and should decode at tens to hundreds of tokens/s on CPU [measure]). That speed is the real efficiency win and the part that can be genuinely novel. Tutor quality is the weak spot; the eval will say how weak.

**Design rule: use the Llama architecture layout.** Decoder-only transformer with RMSNorm, RoPE, SwiGLU, grouped-query attention and tied embeddings, written by the owner in PyTorch. Because the layout matches `llama`, llama.cpp's converter turns it into GGUF and CIPHER runs it with **zero changes to CIPHER** (ADR 21 stays intact). A custom architecture would need new llama.cpp code and is out of scope.

**Sizing (starting point, tune after the toy run).** 12 layers, d_model 768, 12 heads, 4 KV heads, own BPE vocabulary of 16k-32k (small vocab saves parameters), context 2048: about 100-130M parameters. Chinchilla-style budget is ~20 tokens per parameter, so ~2-3B tokens. Compute is about 6 x params x tokens = ~2e18 FLOPs, which on a free T4 pair is on the order of **20-40 GPU-hours [estimate, measure]**, i.e. 1-2 weeks of Kaggle quota in 12-hour sessions with checkpoints. T4 has no bf16: fp16 with a gradient scaler.

**Stages (each has an owner gate and a stop rule).**
- **S0. Learn by building (laptop CPU, $0).** Write the tokenizer trainer, the model, the training loop, the sampler and a checkpoint/resume. Train a ~5-10M model on a small story corpus until it writes coherent sentences. This proves the code end to end in hours and teaches the owner every piece. Study (read, do not copy) Karpathy's nanoGPT/nanochat and the Llama paper; the code is written by the owner, with AI acting as tutor and reviewer.
- **S1. Scale-up dry run (free GPU).** ~30-50M model, ~1B tokens. Check loss curves, throughput, resume after a session cut. Gate: loss still falling, GGUF export loads in llama.cpp and generates the same text as PyTorch.
- **S2. Pretrain (free GPU).** ~100-130M model, ~2-3B tokens, general text plus a share of CIPHER-domain text (tutoring explanations, docs-style text, Q&A). Gate: validation loss and the eval's perplexity-style checks; stop if loss plateaus above the S1 trend.
- **S3. Teach the jobs (SFT).** Supervised fine-tune on the owner's own instruction data: `TOOL_CALL:` examples built from CIPHER's real tool and permission rules, memory-entry Q&A including "not in the entry" refusals, short voice answers, tutor replies. This data is where "created by me" matters most and where a small model can reach high pass rates. Gate: CIPHER-Eval.
- **S4. Quantize and run in CIPHER.** GGUF Q8_0 and Q4_K_M, test through `LlamaCppBackend` and the tool loop. Keep only if it beats the stated bar (below).

**Data, kept honest.**
- General pretraining text cannot be "created by the owner" at 2-3B tokens; it must come from public corpora (candidates: FineWeb-Edu, Wikipedia, public-domain books, TinyStories-style data). Each has its own license (e.g. CC-BY-SA, ODC-By) **[verify each]**; record them in the model card. These are data, not another model's outputs.
- Owner-written: all of S3, the eval set, and the CIPHER-domain pretraining share. The owner may expand it with templates and scripts they write.
- No outputs from closed providers (Claude, OpenAI, Gemini). Open-weight teacher outputs are optional and only if the owner decides they still count as "own work".
- No real owner memory or conversations without explicit approval.

**Success bar (so the project can fail honestly).** CIPHER-1 is adopted for a job only if it beats the best baseline from section 6 on that job's pass rate, **or** it gets within an agreed margin (proposed: 10 points) at several times the speed. A likely and good outcome is a split: CIPHER-1 handles tool-call lines, memory answers and voice replies instantly, and tutoring escalates to a larger open model that CIPHER already supports. That is also the practical meaning of "split the load": two models and deterministic code, with a simple rule-based router first.

**What would be a real research contribution (optional, later).** A tiny model specialized for a bounded agent protocol, reported as eval score vs. size vs. latency on a 7 GB CPU-only laptop. That is a realistic, publishable claim; "world record" is not.

## 9. Open questions for the owner

1. Latency target: is "first token <= 3 s, 40-token answer <= 6 s" right, or do you want the whole reply in 3 s?
2. Is an Ollama-only path acceptable for a base model that the pinned llama.cpp cannot load, or must it work in-process?
3. May the eval and (later) the weights be published, to support an efficiency claim?
4. Is the 4B size acceptable if it clearly beats 2B, given 7.4 GB RAM?

## 10. Proposed DECISIONS entry (for owner approval; not yet added to DECISIONS.md)

### 28. CIPHER-1: Fine-Tuned Small Model, Built Outside the Repo (Proposal)

- **Status:** Proposed (2026-12-03). Needs owner approval.
- **Decision:** CIPHER-1 is a small (~50-150M parameter) decoder-only model trained from scratch by the owner: own PyTorch code, own tokenizer, own CIPHER-job data, free-tier GPUs for pretraining. It uses the Llama architecture layout so it converts to GGUF and runs through the existing `LlamaCppBackend` or Ollama with no CIPHER change. A fine-tuned open model (<= 4B, LoRA/QLoRA) is built only as the comparison baseline and fallback. Training, data and eval code live in a separate repo (`cipher-1-training`); the CIPHER repo gets no new dependency and no model file. CIPHER-1 is adopted per job only if it meets the success bar in `docs/MODEL_PLAN.md` section 8 on the held-out CIPHER-Eval on the owner's laptop.
- **Constraints:** no cloud at runtime; no paid or live API call and no upload of owner data without explicit approval; training data comes from templates, owner-written examples and open-weight teachers whose licenses allow it, never from closed-provider outputs whose terms forbid training; the eval set is never trained on.
- **Reconciles with:** decisions 1, 3 and 5 (local, owned weights, modest hardware), decision 2 and 27 (C++ core, no rewrite; Python only in the separate training repo), decision 9 (every phase has an owner review gate).
- **Rejected:** expecting a from-scratch model to beat Qwen/Gemma at general tasks (not feasible on this hardware; the claim is narrow jobs plus speed); a custom architecture that llama.cpp cannot load; a Rust rewrite or Rust training stack (no speed gain, decision 27); MoE or a custom router network as the first design (RAM-bound, higher risk); claiming a record without a public benchmark.
- **Consequence:** `docs/MODEL_PLAN.md` is the plan of record; results are added to it per phase.
