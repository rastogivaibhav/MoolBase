# HNSW writes at 100K

Each step reran MoolBase Flat, HNSW and Qdrant 1.20.4 with the same input and exact reference IDs as [the buffered baseline](../hnsw-buffered-writes/README.md). Files syn-N.json and real-N.json contain full sweeps. Each entry below is synthetic 384D / GloVe 100D in ms, for one 100-row replacement batch with fsync disabled. Search uses efSearch 192.

| Step | Write | First query | Buffer scan and merge | Commit start to observed publication |
|---|---:|---:|---:|---:|
| 1 trace 9b3454b | 882.74 / 14.05 | 11.97 / 3.95 | 0.141 / 0.091 | 904.72 / 42.35 |
| 2 separate workers cfc98e7 | 11.99 / 34.78 | 9.61 / 12.05 | 0.582 / 0.220 | 32.60 / 70.26 |
| 3 double buffering and incremental compaction dd081b6 | 16.69 / 5.34 | 7.57 / 13.24 | 0.147 / 0.038 | 35.29 / 31.71 |
| 4 packed SIMD scan 0ce711e | 17.43 / 20.59 | 14.55 / 4.53 | 0.038 / 0.107 | 54.10 / 43.49 |

All eight immediate probes ranked the new ID first with 100 buffered rows. All eight post-publication runs ranked 100/100 replacements first. Final held-out recall@10 changed from 42.90% to 42.92% and 96.48% to 96.49% within each build. Independent parallel graph builds vary. The first-query target within 10% of #175 was missed. The graph phase including setup consumed 14.50 / 4.34 ms in step 4. Index lock acquisition took under 1 microsecond in all eight samples. Publication includes the query and polling.

## Direct index pressure

The concurrent reader and 200 writes of 100 rows grew the GloVe index from 80K to 100K. Each batch's last ID had to be immediately searchable at rank one. All runs passed and drained. Original runs overlapped other work. Repeats ran sequentially without other project benchmarks. See stress-N.txt and repeat-N.txt for timings, sampled occupancy, read counts and waits above 10 ms.

| Step | Original p95 / max ms | Repeat p50 / p95 / max ms | Repeat acknowledgement / additional drain s |
|---|---:|---:|---:|
| 1 | 7.45 / 7648 | 1.52 / 3.01 / 2224 | 4.38 / 0.50 |
| 2 | 44.01 / 5868 | 1.67 / 3.27 / 350 | 2.14 / 0.93 |
| 3 | 5.70 / 784 | 1.79 / 3.30 / 303 | 1.69 / 0.65 |
| 4 | 2.84 / 685 | 0.21 / 2.44 / 448 | 1.86 / 0.60 |

The final repeat's worst write waited 447.83 ms for room. The 100 ms target remains unmet. Step 4 improved repeat p95 but had a higher maximum than step 3. The probe excludes WAL and database locks. Database writers can still hold the database lock while waiting. Two 4096-row blocks double the maximum pending rows. A second worker starts on compaction demand. Individual oversized batches remain synchronous. No durable layout changes. Recompile direct concrete C++ index consumers.

## Reproduction and limitations

Use the [Phase 3B environment and sweep commands](../hnsw-phase3b/README.md). In WSL, MoolBase ran pinned to CPUs 0,2,4,6 for synthetic and 8,10,12,14 for GloVe. Qdrant used 0,2,4,6 in step 1 and 16–19 subsequently. Two interrupted readiness polls required fresh Qdrant runs. The final retry allowed one reconnect for a read-only status GET. The host was shared, with substantial load variation including an outlying step 1 synthetic commit. Single samples cannot establish a first-query speedup or an engine ranking.

For the direct probe, set OPENBLAS to the library path and use the parent of the real/data file as the working directory. Keep assertions enabled for intermediate versions.

```bash
g++ -std=c++20 -O3 -mavx2 -mfma -mf16c -fopenmp -DGRAPHENEDB_HAS_FAISS \
  -DGRAPHENEDB_HNSW_SWEEP -Iinclude -I"$FAISS_SRC" bench/hnsw_pressure.cpp \
  "$FAISS_LIB" "$OPENBLAS" -o "$work/pressure"
(cd "$work" && OPENBLAS_NUM_THREADS=1 taskset -c 16-19 ./pressure)
```

Verification included 61 default, 75 cognition, 80 extended and 62 FAISS CTest executions, production FAISS, LeakSanitizer, pilot and package checks. Separate fsync-enabled FAISS tests passed clean close and WAL-only recovery in both directions against #176.
