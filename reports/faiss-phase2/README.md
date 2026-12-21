# Phase 2 — exact CPU vector search

Medians of five runs per engine. [Per-run results](merged.json) include the worst recall for each run.

| Engine | p50 ms | p95 ms | p99 ms | Queries/s | Peak RSS MiB | Recall@10 |
|---|---:|---:|---:|---:|---:|---:|
| MoolBase Flat | 42.41 | 45.35 | 48.82 | 23.40 | 331.6 | 100% |
| FAISS IndexFlatIP | 6.34 | 7.35 | 7.95 | 154.86 | 198.3 | 100% |

FAISS delivered 6.62× the median throughput. Both matched every reference set across all 1,000 queries.

## Scope

- One corpus of 100,000 unit-normalized 384-dimensional float32 vectors. The existing recall generator uses independent Gaussian draws with seeds 1000000 + row. Each pair uses 200 distinct queries seeded with 2000000 + 7919 × global query number (0–999). Normalization uses double precision before rounding to float32.
- Both engines scan all records on one CPU thread. MoolBase uses the public current-snapshot `GrapheneDB::vector_search` with its native Flat index. Standalone FAISS uses `IndexFlatIP` on the same normalized data. An independent double-precision exhaustive cosine scan supplies top-10 ID sets. Recall counts overlap regardless of order.
- The execution shard runner alternates engine order. Each process warms up with five extra queries. Times cover individual search calls only. QPS divides query count by summed search time. Percentiles use sorted index floor((n−1) × p/100). Memory covers the whole process including loading and allocation peaks. MoolBase holds both database and index state. FAISS holds a standalone index.
- Setup uses 100-node batches with commit fsync off. This measures warm reads only. It does not measure durability, index construction, approximate search, concurrency or real embedding distributions.
- MoolBase scans a hash map and recomputes both norms in double precision for every candidate. FAISS can use a contiguous inner-product scan. Profiling would be needed to separate these costs.

## Reproduce

Base `2c513a0`, Intel Core Ultra 7 155H, Ubuntu 24.04 on WSL2, GCC 13.3, OpenBLAS 0.3.26, CPU FAISS v1.9.0 (`d243e628880676332263347817b3fe7f474b8b5b`). Requires GNU time, Python 3, OpenMP and BLAS/LAPACK development libraries. Use the same OpenBLAS library for both BLAS and LAPACK. Run from the repository root on a CPU supporting the flags below.

```bash
work=$(mktemp -d)
flags="-mavx2 -mfma -mf16c"
git clone --depth 1 --branch v1.9.0 https://github.com/facebookresearch/faiss.git "$work/faiss"
cmake -S "$work/faiss" -B "$work/lib" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS="$flags" -DFAISS_ENABLE_GPU=OFF -DFAISS_ENABLE_PYTHON=OFF \
  -DFAISS_ENABLE_MKL=OFF -DBUILD_TESTING=OFF -DBLA_VENDOR=OpenBLAS
cmake --build "$work/lib" --target faiss -j8
cmake -S . -B "$work/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS="$flags" \
  -DGRAPHENEDB_BENCH_FAISS=ON -DFAISS_INCLUDE_DIR="$work/faiss" \
  -DFAISS_LIBRARY="$work/lib/faiss/libfaiss.a" -DBLA_VENDOR=OpenBLAS
cmake --build "$work/build" --target graphenedb_faiss_bench -j6
exe="$work/build/graphenedb_faiss_bench"
python3 scripts/run_faiss_baseline.py "$exe" "$work/smoke" --smoke
python3 scripts/run_faiss_baseline.py "$exe" "$work/runs"
```
