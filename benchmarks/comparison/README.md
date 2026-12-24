# P19 · MoolBase, SQLite and Graphiti on the same corrections

The three published audit.3 scenarios (incident, corrected preference, conflicting supplier reports), which answer three of the frozen P16 tasks, replayed one event at a time through each store.

**What this shows:** whether each setup keeps the right facts through corrections and a reopen, what code it took, and where they differ. **What it does not show:** which database is better or faster. The inputs are small, synthetic and written by the MoolBase project.

## Arms

| Arm | Store | Who decides the answer |
| --- | --- | --- |
| `moolbase` | Published audit.3 compiled package and showcase adapter | The engine's reasoning runtime |
| `sqlite` | One evidence table, [sqlite_arm.py](sqlite_arm.py) | A small policy in [common.py](common.py) |
| `graphiti-structured` | `graphiti-core` 1.0.1 on embedded FalkorDB, edges saved directly | The same small policy |
| `graphiti-pipeline` | Same, but each event goes through `add_triplet` with `qwen2.5-coder:7b` | The same small policy |

The policy drops refuted hypotheses and picks the one with the most verified source families. It is one reasonable rule, not ground truth, and not MoolBase's rule.

## Correctness

Facts are checked after every event against what the event log implies: which observations are active, how many source families support each answer, how many of those are verified, and which answers are refuted. "Final answer" means the fixtures' intended one.

**Read the MoolBase row narrowly.** Only the count of supporting source families comes from the engine. Which observations are active, verified or refuting is read from the showcase adapter's in-memory record list, because the engine output does not report it separately. For those three facts the check tests the adapter, not the engine.

| Arm | Fact mismatches | Final answer intended | Same after close and reopen | Runs |
| --- | --- | --- | --- | --- |
| moolbase | 0 | 3 of 3 scenarios | yes | 5 each |
| sqlite | 0 | 3 of 3 | yes | 5 each |
| graphiti-structured | 0 | 3 of 3 | yes | 5 each |
| graphiti-pipeline | 0 on incident and preference; conflict diverged in every run | 3 of 3 | yes | 3 each |

**Graphiti's automatic correction.** In all three conflict runs, adding the verified production schedule (a 21-day backlog) made Graphiti invalidate the earlier unverified forum post, which also claimed a 21-day backlog. That removed one active observation and one supporting source for the rest of the replay. The answer did not change, because the policy ignores unverified support. In one of three preference runs it also invalidated the old profile when the update arrived, which the application was about to retire anyway. This is one small local model with a stand-in embedder, so it says nothing about Graphiti with its default or recommended models. Graphiti merged no observations.

**Where answers differ.** At one point in the incident replay, just after the release explanation is refuted, MoolBase reports no selected answer (`contested`). The small policy moves straight to the other explanation. In the other 24 compared steps, the SQLite, structured Graphiti and MoolBase answers agree. Neither behavior is scored as correct.

## Invalid input

| Case | moolbase | sqlite | graphiti-structured |
| --- | --- | --- | --- |
| Retire an unknown or already retired record | rejected by adapter | rejected by adapter | rejected by adapter |
| Duplicate ID, alone or as a replacement | rejected by adapter | rejected by database constraint | rejected by adapter |
| Unknown hypothesis, blank source | rejected by adapter | rejected by database constraint | rejected by adapter |
| A copy from the same source adds no support | passed | passed | passed |

SQLite and Graphiti stores were read after each rejection and were unchanged. The MoolBase showcase CLI exits on rejection, so its state after rejection was not observed here. "Adapter" means the guard is application code. For MoolBase that is the published showcase adapter, not the core database.

## Adapter work

Non-blank, non-comment lines. A size cue only: the files do different jobs.

| File | Lines |
| --- | --- |
| MoolBase `engine.cpp` (published; includes JSON output and browser exports) | 200 |
| `moolbase_arm.py` (reads engine output) | 24 |
| `sqlite_arm.py` | 42 |
| `graphiti_arm.py` (both modes, stand-in embedder, model plumbing) | 150 |
| `common.py` view and policy, used by the SQLite and Graphiti arms | 44 |

MoolBase's extra lines buy an engine that reports `contested`, opposition and receipts. This comparison does not score those, and the SQLite and Graphiti arms do not reproduce them.

For Graphiti the application also had to supply an embedder and reranker, turn off telemetry, add every input guard, and order the replacement and retirement writes itself.

## Persistence

Every arm closed and reopened its database on disk without starting a new process. The published MoolBase showcase does not reload its evidence list or prior reasoning state in a new process, so **restart across processes is unmeasured**. Its reopen check covers the engine's answer and bundle; the evidence list is the adapter's memory.

## Timing

Median wall seconds per scenario on an Intel Core Ultra 7 155H laptop, WSL2, about 16 GB. The GPU is an RTX 3050 6 GB; how much of the model ran on it was not recorded.

| Arm | Whole scenario | Events and reads only | What the whole figure includes |
| --- | --- | --- | --- |
| moolbase | 0.10–0.11 | not separable | process start, input file, reasoning after every event, reopen |
| sqlite | 0.08–0.09 | 0.07–0.08 | in-process, one commit per event, trivial policy |
| graphiti-structured | 8.0–8.5 | 0.04 | about 8 s is closing and reopening the embedded server |
| graphiti-pipeline | 26–33 | 18–24 | 7 or 8 model calls, plus the same close cost |

These boundaries differ, so the numbers must not be ranked. No load, concurrency or data-size test was run.

## Not measured

Graphiti `add_episode` extraction from raw text, a real embedding model or retrieval quality, Neo4j or a FalkorDB server, hosted or larger models, crash or partial-write faults, scale, and the effort a developer unfamiliar with each tool would need. One agent wrote the SQLite and Graphiti adapters once.

## Reproduce

Linux x86_64 with Python 3.12, CMake and a C++20 compiler. Build the showcase from the published audit.3 packages using the [live install guide](https://moolbase.rasvai.com/INSTALL.html); the database ZIP starts `038a1c8d` and the examples ZIP `1fcc54a0`. The guide files in this branch may describe an older build. Then:

```sh
cd benchmarks/comparison
python3 -m venv venv
./venv/bin/pip install -r requirements.txt
./venv/bin/python -m unittest
./venv/bin/python run.py out.json --moolbase /path/to/moolbase_customer_showcase
./venv/bin/python run.py pipeline.json --arms graphiti-pipeline --repeat 3
```

The pipeline arm needs an OpenAI-compatible model server (`--llm-base-url`, default Ollama). `--llm-curl` reaches a Windows-hosted server from WSL. Model output can vary between machines and versions.

Raw results, including every step and each negative case: [deterministic](results/deterministic.json), [Graphiti pipeline](results/graphiti-pipeline.json). Model `qwen2.5-coder:7b` digest `dae161e27b0e`, Ollama 0.40.25. Database package SHA-256 `038a1c8d…9ac49`, examples `1fcc54a0…a431`; full versions are in the result files.
