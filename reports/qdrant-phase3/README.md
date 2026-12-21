# Phase 3 — Qdrant and MoolBase at 100K

Median of five paired trials. [Trial data and receipts](merged.json)

| Timing boundary | p50 ms | p95 ms | p99 ms | Queries/s | Peak RSS MiB | Recall@10 |
|---|---:|---:|---:|---:|---:|---:|
| MoolBase embedded | 7.46 | 9.66 | 14.04 | 126.26 | 328.2 | 100% |
| Qdrant server-reported | 8.93 | 14.44 | 18.59 | 100.35 | 395.7 | 100% |
| Qdrant loopback HTTP | 9.45 | 15.31 | 19.25 | 95.27 | 395.7 | 100% |

MoolBase measures a direct embedded call. Qdrant reports elapsed time in its API response. The HTTP row times the same Qdrant queries over a persistent loopback connection through receipt of the response body, excluding client JSON encoding and decoding. Queries/s is the reciprocal of mean latency per trial. These boundaries differ, so the results cannot establish which search kernel is faster. Peak RSS includes ingestion and all server state for Qdrant, excluding the Python client.

## Workload

- [Phase 2](../faiss-phase2/README.md) generator, independent double-precision cosine reference and shard runner. Same 100,000 normalized 384D float32 records, 5 warmups per engine per trial and 1,000 distinct timed queries. Each pair alternates order and loads fresh instances. Qdrant receives round-trip float32 JSON. The runner checks the exact count and validates ten distinct in-range IDs per query.
- One outstanding query. Both processes and the driver pinned to logical CPU 0. MoolBase uses native Flat through vector_search. Qdrant uses Cosine, one shard, HNSW m=0, indexing threshold 0 and exact=true, returning no payloads or vectors. Timings exclude setup. No conclusions about approximate HNSW search, concurrent load, durability or writes.
- Intel Core Ultra 7 155H, Ubuntu 24.04 WSL2, Linux 6.6.87.2, GCC 13.3 Release, MoolBase base c14b935, official Qdrant 1.20.4 x86-64 musl binary. The benchmark launches a temporary authenticated loopback server with telemetry disabled and removes its data after each trial.

## Reproduce

Run on Linux with GNU time, Python 3, CMake and a CPU supporting the flags below. The Qdrant target requires no FAISS installation.

```bash
set -eu
work=$(mktemp -d)
curl -fsSL https://github.com/qdrant/qdrant/releases/download/v1.20.4/qdrant-x86_64-unknown-linux-musl.tar.gz -o "$work/q.tar.gz"
echo "fedecfafd69993441912f779323b8a016145c05ec00feafc13ca71984c09fe38  $work/q.tar.gz" | sha256sum -c -
tar xf "$work/q.tar.gz" -C "$work" qdrant
cmake -S . -B "$work/build" -DCMAKE_BUILD_TYPE=Release -DGRAPHENEDB_BENCH_QDRANT=ON \
  -DCMAKE_CXX_FLAGS="-mavx2 -mfma -mf16c"
cmake --build "$work/build" --target graphenedb_qdrant_bench -j6
exe="$work/build/graphenedb_qdrant_bench"
python3 scripts/run_qdrant_baseline.py "$exe" "$work/smoke" "$work/qdrant" --smoke
python3 scripts/run_qdrant_baseline.py "$exe" "$work/runs" "$work/qdrant"
```
