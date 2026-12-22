# P0–P2 sealed idle protocol

Freeze before P2. Base c14b935. No engine or existing research contract edits.

## P0 — evidence inventory

Rebuild cognition in Release with the server, run full CTest, repeat L09 and native L13 and hold the original L14 fixture quiet for 300 seconds. Map results to the [L15 retrospective](../../docs/COGNITIVE_RESEARCH_CLOSURE.md). Distinguish current execution from archived live model evidence. The L14 test reads probes between cycles. Add a no-query arm to remove that ambiguity.

## P1 — data and controls

Use [L09](../../tests/test_cognitive_blind_qualification.cpp) and [L14](../../tests/test_cognitive_sealed_background.cpp) product algebra. The API consumes typed equations. ProofWriter and RuleTaker need logic adapters, CLUTRR needs relation semantics, FEVER, HoVer, MuSiQue and 2Wiki need evidence extraction, CLadder needs interventions and LongMemEval needs temporal memory. Encoding their answers as trusted product axioms would invalidate a blind comparison. Defer those datasets and model-assisted RAG to separately qualified tracks. No public corpus or external inference in this test.

[Generator](../../scripts/idle_baseline.py) uses Python 3, seeds 4101–4110, randomized insertion order, disjoint symbol names and input stream seed XOR 0xC0FFEE. Each world has two matching shallow chains, two deeper chains, one unique exponent-seven chain and one missing link. Each scope also receives an unknown-output probe. Five solvable and seven unsupported tasks per world. Shuffle changes and labels are frozen. Generate 32 held-out signed integer pairs per task only after all three runs. An independent recursive exponent expansion checks derived identities and computes an exact answerability ceiling. Counting unit is the task, not each numeric row. Worlds are synthetic variants, not independent samples of natural language.

Close one seeded fsync-enabled DB and copy it for each arm. Static is the unchanged T0 control. Idle uses the existing opt-in worker. Sync invokes that scheduler just before evaluation, without waiting, using the same per-cycle limits until quiescence. Compare actual work counts, not assumed CPU equality. The symbolic ceiling uses direct algebra, not a fourth database. No learner receives test questions, labels, corrective feedback or model calls. Process separation and trusted local code, not an OS security sandbox. Score after clean close in new processes, then restart the idle worker and score again.

## P2 — decision rules

Primary measure is fraction of solvable tasks answered correctly via native skill selection, with abstentions counted as misses. Compare idle minus static to the proposed +15 percentage point target. Separate advantage over sync from earlier availability. L14 is the current engine so the proposed +10 points over it requires a future candidate. Report by family, false answers, unsupported answers, invalid derived identities, primitive drift, restart changes, process CPU, disk growth and work. Require zero false results or seal violations. Any violation aborts and invalidates a passing claim. Require no new writes after settled restart. Do not infer semantic truth, learning unseen laws, neural training or open-ended improvement.

Worker settings are 100 ms idle, 10 ms poll, 256 records, one epoch and one new rule per slice. Limit 64 cycles and 60 seconds to settle, with process timeout hold + 90 seconds. No interaction beyond status polling during learning. Hold nine worlds for two seconds after settlement and the last for ten minutes with minute status checks. Require unchanged version, cycles, pair checks and self-play steps. This is a quiet-state diagnostic. Reserve the proposed 1–72 hour soak for sustained learning or separate stability qualification. No rewards for spinning.

## Reproduction on Linux

From a clean checkout containing this protocol, use fresh output paths.

```bash
cmake -S . -B build -DGRAPHENEDB_ENABLE_COGNITION=ON -DGRAPHENEDB_BUILD_TESTS=ON -DGRAPHENEDB_BUILD_SERVER=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build -j4
ctest --test-dir build --output-on-failure -j2
build/graphenedb_cognitive_blind_qualification_tests 20261214
python3 scripts/cognitive_comparative_benchmark.py --fixture build/graphenedb_cognitive_comparative_fixture --mode native
build/graphenedb_cognitive_sealed_background_tests 300
g++ -std=c++20 -O2 -pthread -DGRAPHENEDB_ENABLE_COGNITION=1 -Iinclude bench/idle_probe.cpp build/libgraphenedb.a -o build/idle_probe
python3 scripts/idle_baseline.py build/idle_probe worlds.jsonl
```

Trace columns are phase, cumulative elapsed ms, cumulative process CPU microseconds, DB snapshot, cycles, pair checks, self-play steps. CPU includes scheduling and polling, excludes open, close and evaluation. Disk is logical file bytes after close. No per-query timing conclusions from this driver.
