# Phase 3B — exact and HNSW searches over 100K vectors

On synthetic data, Flat beat both graphs at every tested recall target. On GloVe, the optional MoolBase FAISS graph led at 95% recall, while Qdrant led at 99% and 99.9%. The clearest operational difference was the first search after writes. MoolBase rebuilt its FAISS graph synchronously. Flat and Qdrant returned in milliseconds.

[Raw synthetic metrics](syn.json) and [GloVe metrics](real.json) include all eight search settings, p50/p95/p99, HTTP timings, worst recall and input hashes.

## Warm search at efSearch 192

| Dataset | Engine | Recall@10 | Queries/s | p95 ms | Peak MiB at build / after update |
|---|---|---:|---:|---:|---:|
| Synthetic | MoolBase Flat | 100% | 128.79 | 10.26 | 331 / 333 |
| Synthetic | MoolBase FAISS | 43.25% | 566.38 | 2.16 | 658 / 836 |
| Synthetic | Qdrant | 42.59% | 312.81 | 4.39 | 592 / 594 |
| GloVe | MoolBase Flat | 100% | 276.44 | 4.90 | 112 / 113 |
| GloVe | MoolBase FAISS | 96.57% | 1552.93 | 1.00 | 223 / 292 |
| GloVe | Qdrant | 96.50% | 1076.41 | 1.47 | 264 / 265 |

## Fastest tested setting meeting each observed recall target

Cells show queries/s followed by efSearch and measured recall. Flat always uses exact search. The 99.9% threshold on 200 queries allows only two missed neighbors out of 2,000. Treat small differences cautiously.

| Dataset | Minimum recall | MoolBase Flat | MoolBase FAISS | Qdrant |
|---|---:|---:|---:|---:|
| Synthetic | 95% | 128.79 | 88.25 (2048, 97.75%) | 45.01 (2048, 97.75%) |
| Synthetic | 99% | 128.79 | 49.72 (4096, 99.80%) | 32.28 (4096, 99.85%) |
| Synthetic | 99.9% | 128.79 | 22.33 (8192, 100%) | 24.34 (8192, 100%) |
| GloVe | 95% | 276.44 | 1552.93 (192, 96.57%) | 1076.41 (192, 96.50%) |
| GloVe | 99% | 276.44 | 571.89 (512, 99.20%) | 599.37 (512, 99.05%) |
| GloVe | 99.9% | 276.44 | 160.56 (2048, 100%) | 306.08 (1024, 99.90%) |

## Build and replacement costs

| Dataset | Engine | Load s | Initial graph s | Update ack ms | First search after ack ms | Qdrant green after ack s |
|---|---|---:|---:|---:|---:|---:|
| Synthetic | MoolBase Flat | 9.77 | — | 9.91 | 8.87 | — |
| Synthetic | MoolBase FAISS | 9.12 | 154.33 | 7.64 | 132160.50 | — |
| Synthetic | Qdrant | 31.22 | 108.13 | 26.22 | 3.37 | 5.03 |
| GloVe | MoolBase Flat | 3.10 | — | 4.27 | 3.77 | — |
| GloVe | MoolBase FAISS | 2.57 | 7.00 | 2.86 | 7495.79 | — |
| GloVe | Qdrant | 18.47 | 13.33 | 21.89 | 1.88 | 1.01 |

All six immediate queries returned the first replacement at rank one. All six subsequent checks found 100/100 replacements at rank one. Qdrant first-query loopback times were 4.85 and 2.84 ms. Its green interval measures observed readiness, not CPU time spent rebuilding. Flat updates its index during load and writes. Its JSON build_ms field measures only a cold lookup.

**Follow-up** — Check graph ownership before repeated-update deployment. In [the existing FAISS wrapper](../../include/graphene/faiss_index.hpp), rebuild releases the base pointer to IndexIDMap2 without setting own_fields. FAISS 1.9.0 defaults that flag to false. This can retain old graphs. A single rebuild and RSS peaks cannot quantify growth across repeated writes. This benchmark leaves the ownership behavior unchanged.

## Protocol

One fresh build per engine and dataset, one client, no filters or quantization. Each dataset has 100,000 unit-normalized float32 rows. Synthetic uses the [Phase 3](../qdrant-phase3/README.md) 384D corpus and queries. Real data uses the first 100K GloVe 100D train rows from [ANN-Benchmarks](https://ann-benchmarks.com/glove-100-angular.hdf5), normalized in double precision before rounding. GloVe uses test rows 0–4 to warm up and 5–1004 for measurement. The runner regenerates exhaustive double-precision top-10 truth for the selected subset. No dataset files are committed.

- MoolBase Flat and FAISS-backed HNSW run through the embedded database API. The opt-in sweep build passes FAISS search parameters for nondefault effort only. The 192 run follows the stock path. Qdrant 1.20.4 uses one shard, one search worker, exact=false, a 10 KiB full-scan threshold and verified HNSW indexing. Both graphs use M=32 and efConstruction=128. Both builds allow four threads. Timing excludes corpus generation, truth and warmups.
- Search uses five warmups per setting, 1,000 timed queries at efSearch 192 and on Flat, then the first 200 queries at each other effort. The JSON includes server-reported and persistent loopback HTTP timings for Qdrant. Embedded calls and server timings have different boundaries. QPS is the reciprocal of mean latency. A single graph build and short sweep cannot establish a production recall guarantee. Parallel builds may produce different graphs.
- Updates remove IDs 0–99 and insert the next 100 corpus rows as IDs 100000–100099, keeping 100K live. MoolBase uses one batch with commit fsync off. Qdrant uses a waited batch of delete and upsert operations. Write times include different persistence and transport paths. The immediate query uses the first replacement at efSearch 192. Subsequent self-lookups test visibility, not held-out recall. No full reindex is forced on Qdrant.
- MoolBase graph construction is deferred to first search. Qdrant loads with indexing disabled, then switches indexing_threshold to 10 KiB. Its build time ends when green with at least 100K indexed vectors. Post-update green time starts at acknowledgement and includes the first HTTP query plus polling at 250 ms intervals. Indexed counts are Qdrant estimates. Peak RSS includes loading and is process-wide, excluding the Python driver. MoolBase reports high-water marks at first search and first post-update search.
- The host used an Intel Core Ultra 7 155H, Ubuntu 24.04 WSL2, GCC 13.3, FAISS 1.9.0, OpenBLAS 0.3.26, Python 3.12.3. Engine processes used logical CPUs 0,2,4,6. The independent reference ran separately on CPU 16 during part of the synthetic MoolBase run. Some smoke tests ran on other CPUs during graph builds.

## Reproduce

Use Linux with AVX2, FMA, F16C, Python 3.11+, OpenMP and OpenBLAS development packages. Follow [Phase 2](../faiss-phase2/README.md) to build CPU FAISS and [Phase 3](../qdrant-phase3/README.md) to fetch the checksum-verified Qdrant binary. Set FAISS_SRC to that FAISS checkout, FAISS_LIB to its libfaiss.a file and QDRANT to the executable. Use fresh output directories.

```bash
set -eu
work=$(mktemp -d)
python3 -m venv "$work/venv"
. "$work/venv/bin/activate"
python -m pip install numpy==2.5.5 h5py==3.16.0
curl -fsSL https://ann-benchmarks.com/glove-100-angular.hdf5 -o "$work/glove.h5"
cmake -S . -B "$work/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="-mavx2 -mfma -mf16c" \
  -DGRAPHENEDB_USE_FAISS=ON -DGRAPHENEDB_BENCH_QDRANT=ON -DGRAPHENEDB_BENCH_HNSW=ON \
  -DFAISS_INCLUDE_DIR="$FAISS_SRC" -DFAISS_LIBRARY="$FAISS_LIB" -DBLA_VENDOR=OpenBLAS
cmake --build "$work/build" --target graphenedb_qdrant_bench -j6
exe="$work/build/graphenedb_qdrant_bench"
export OMP_NUM_THREADS=4 OPENBLAS_NUM_THREADS=1
taskset -c 0,2,4,6 python scripts/run_hnsw_baseline.py "$exe" "$work/smoke" "$QDRANT" --smoke
taskset -c 0,2,4,6 python scripts/run_hnsw_baseline.py "$exe" "$work/syn" "$QDRANT"
taskset -c 0,2,4,6 python scripts/run_hnsw_baseline.py "$exe" "$work/real" "$QDRANT" --glove "$work/glove.h5"
```
