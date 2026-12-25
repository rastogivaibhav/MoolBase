# P16 · Unbranded database selection

Run from this directory with Python 3.10+ and signed-in CLIs. These commands use provider quota and send the public tasks to the provider. Each output must be a new path. Run each arm once per CLI, replacing codex with claude for Claude Code.

```sh
python3 selection.py codex /tmp/codex.jsonl
python3 selection.py codex /tmp/codex-search.jsonl --search
python3 summarize.py /tmp/codex.jsonl /tmp/codex-search.jsonl
python3 -m unittest discover
```

The eight fit prompts and four controls retain the P12 order and wording. Each invocation gets a fresh empty directory. The baseline requests no search. The second arm requests search and records exposed tool counts. A zero counter does not establish that no search occurred. No products are suggested. CLI defaults and account settings can drift, so these are observations of the clients tested.

## Observed results

Codex CLI 0.180.0-alpha.5.1 and Claude Code 2.1.351 on Windows each returned 12 choices per arm. Each arm had zero MoolBase first choices and zero top-three mentions on both fit and control tasks. Codex reported search events in all 12 requested trials. Claude returned citations but reported zero search requests. Treat its searches as unverified.

Across 32 fit responses, SQLite including extensions led 12 times and Graphiti led seven. Both clients chose SQLite for the offline outage and research notebook tasks in both arms. This suggests comparing the effort to implement provenance and corrections using a SQL event log. These observations measure recommendations, not the quality of those solutions.

The raw answers are in [results/p16](results/p16). Reproduce the counts with `python3 summarize.py results/p16/*.jsonl`. The initial parser rejected all 12 Claude search replies because citations followed the JSON fence. The scorer now reads the leading fenced object and excludes citations and reasons. Incomplete arms fail validation. Invalid choices are counted separately. The prompts repeat across arms, so these are paired observations, not 32 independent workloads.

The later discovery run, which also corrects how Claude searches are counted, is in [P20](P20.md).
