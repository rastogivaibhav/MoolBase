# Idle reasoning baseline on master c14b935

[Protocol and code frozen at 4166511](PROTOCOL.md) before the new worlds were measured. Ubuntu on WSL, GCC 13.3, Python 3.12.3, Release with optional cognition enabled, local storage and no model calls. No change to the engine. The 300-second L14 replay and the independent experiments overlapped, so timings are descriptive.

## P0 — what reproduced

| Stage | Fresh evidence | Boundary |
|---|---|---|
| L00–04 | [CTest](regression.txt) covered the native cycle, background lifecycle, priorities, self-play and cognition boundaries | Trusted conditional product axioms, bounded search |
| L05–07 | Abstractions, checked skills and sharing tests passed | Sharing is host-mediated |
| L08 | Displacement oracle passed | No new live model comparison |
| L09 | [All six archived seeds](blind.txt), 72 trials, 4,608 held-out evaluations, 72 unsupported abstentions and 144 denied controls | Generated algebra, previously used seeds |
| L10–12 | [Teacher fixture](transfer.txt) 100/100 with invalid proposals denied, six of six correspondences, adaptive coverage 0 → 2 → 4 → 6 of seven | No new teacher inference. Direct symbolic evaluation covered seven from the start |
| L13 | [Native comparison](native.json) answered 800/1,200 correctly and abstained on 400. Symbolic fallback reached 1,200/1,200 | Total request time about 71 ms native versus 0.12 ms compiled. This workload favors direct calculation |
| L14 | [Original test](sealed.tsv) went from 0/7 to 6/7 with seven rules and three abstractions in 1.63 s. No new cycles over 300 seconds. Restart passed | Original test performs intermediate skill probes |
| L15 | 75/75 local CTests passed on master | [Historical closure](../../docs/COGNITIVE_RESEARCH_CLOSURE.md) remains separate from this evaluation. No fresh release qualification or pinned LLM run |

## P1 — inputs and validity

The no-query worker only receives a database path and quiet interval after seeding. A separate scorer opens it after shutdown. The controls use copies of the same closed database, with static measured at T0. Held-out numeric values and answers never go to the worker. This separation assumes trusted code. It does not prevent a malicious process from reading local files.

The ten seeds produced only two recurring exponents (3 and 4, five worlds each). The 32 numeric tests per task exercise calculation, not 32 independent reasoning problems. Repeated patterns in different scopes are not independent factual sources. The [protocol](PROTOCOL.md) documents why natural-language benchmarks and frozen-model RAG require separate adapters. No dataset generalization or superiority over RAG is claimed.

## P2 — measured outcome

Idle cognition made more skills available before the first request, but offered no accuracy advantage over running the same scheduler on demand. [Per-world measurements](worlds.jsonl) cover ten worlds.

| Arm | Solved tasks | Correct numeric rows | Unsupported refusals | Median compute window | Median CPU |
|---|---:|---:|---:|---:|---:|
| Static skill lookup | 0/50 | 0/1,600 | 70/70 | 0 ms | 0.017 ms |
| Idle | 40/50 | 1,280/1,600 | 70/70 | 1,559.5 ms | 14.10 ms |
| Synchronous | 40/50 | 1,280/1,600 | 70/70 | 116 ms | 5.67 ms |
| Direct symbolic ceiling | 50/50 | 1,600 generated labels | by construction | unmeasured | unmeasured |

Idle gained 80 percentage points versus static skill lookup in every world, exceeding the proposed 15-point threshold. The static DB still holds all premises. It simply has no derived skills. The symbolic ceiling is the independent oracle, not a competing model. Both active arms solved all 20 shallow and 20 deep repeated-pattern tasks, missed all ten singletons and gave no wrong answers. There were no primitive changes or algebraically invalid derived rules among 90 checked rules per active arm. Zero observed errors on this narrow suite is not a general safety guarantee.

Work matched within each world (13 cycles, 129 pair checks and identical self-play step counts). Both added a median 9,763.5 file bytes. All ten idle worlds passed restart equivalence. The last world's ten-minute hold showed no further writes, cycles, pair checks or self-play. Polling and observation still used 3.17 process CPU seconds. This is evidence of finite consolidation, not continuous improvement. No new algorithm was evaluated against L14.

## Exploratory diagnosis after seeing the misses

[Separate contrast](witness.jsonl) on five new seeds, 5101–5105. Before sealing each database we supplied one additional scope containing either a different exponent (6) or a matching exponent (7). In all ten cases the single-scope target equation was present in the derived rules. With the different exponent, the target returned 0/160 rows. With the matching exponent, it returned 160/160 correct rows. Negative probes were refused throughout. No evidence was added during idle time.

This matches [abstraction proposal](../../src/cognitive.cpp#L404), which requires two scopes, and [skill selection](../../src/cognitive.cpp#L519), which skips derived rules without a recognized pattern. A second occurrence makes an existing result executable as a skill. It does not establish that either source is true.

## Decision and priorities

1. Test a separate, proof-checked answer path for a single scoped deduction against direct algebra. Preserve the two-scope requirement for reusable skills. Measure latency, wrong answers and invalidation when a premise is retired.
2. Before adding more cycles, qualify unseen graph structures, conflicting premises, circular support, paraphrased duplicates and underdetermined questions with an external evaluator. The current missing-link and unknown-symbol probes are much easier.
3. Compare idle precomputation with equal-work synchronous reasoning on first-request latency, storage and foreground interference. Run longer resource soaks separately. More quiet time alone supplies no new evidence.
4. Only after an independently checked evidence adapter exists, evaluate semantic correction and transfer against a frozen-model RAG control. No neural training or autonomous real-world discovery was tested here.

## Replay

Follow [the build and baseline commands](PROTOCOL.md). For the historical replays, additional contrast and offline verification use these commands from the repository root.

```bash
for seed in 20261214 3850663036 3733759571 2040327537 2615889227 1880284676; do
  build/graphenedb_cognitive_blind_qualification_tests "$seed"
done
build/graphenedb_cognitive_adaptive_coverage_tests
build/graphenedb_cognitive_analogies_tests
build/graphenedb_cognitive_teacher_tests
python3 scripts/idle_witness_check.py build/idle_probe
python3 scripts/verify_idle_evidence.py
```

The verifier checks the committed summaries and exercises five deliberately corrupted scorer inputs. Replaying the actual experiments is necessary to independently regenerate answers and rules.
