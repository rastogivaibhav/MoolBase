# Resumable benchmark execution

This standalone Python 3.10+ runner adapts the ordinal partitioning and strict
merge checks from GJ-Eval (`af4d83d`). It does no scoring. Supply a JSONL file
of independent, label-free tasks with exactly two fields per row, for example
`{"id":"world-1:0","input":{"question":"What changed?"}}`. Use unique string
IDs. Keep private answers out of the input, including nested fields.

From the repository root, substitute your own trusted adapter and revision.

```bash
args=(--tasks tasks.jsonl --system demo --revision demo-v1 --count 2 --directory run-01)
python3 benchmarks/execution/shards.py run "${args[@]}" --adapter python3 adapter.py
python3 benchmarks/execution/shards.py merge "${args[@]}"
python3 benchmarks/execution/test_shards.py -v
```

The adapter receives one task plus `system` on stdin and writes one JSON object
to stdout. Send diagnostics to stderr. Example response:

```json
{"id":"world-1:0","system":"demo","status":"ok","result":"new observation","receipt":{"provider":"local","requested_model":"example","model":"example-v1"}}
```

The default run is serial with a 30-second timeout per call. Set `--timeout`
or select one zero-based shard with `--index` before `--adapter`. Task ordinal
modulo shard count assigns ownership. Give each parallel worker a separate
index and respect provider limits. Use a local filesystem supporting hard links.

Repeat the run to validate and skip completed shards. Interrupted shards replay
in full, so adapters should tolerate retries. Change the revision for any
adapter, model or configuration change and start a fresh directory. Use
nonsecret identifiers. Checksums detect accidental corruption, not malicious
rewrites. Merge accepts only complete ordered coverage with consistent
provenance. Consume `merged.json` only after a successful merge. Published
files are never overwritten. Keep runs outside the repository.
