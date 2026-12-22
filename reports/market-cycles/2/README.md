# Cycle 2 — bound search scratch space

[Cycle 1](../1/README.md) left as many as 19896 pending rows at peak. The normal HNSW merge previously reserved a result for each buffered row and materialized every score before selecting the best k. The new path retains at most k candidates across all sources. For k=10 and 19600 pending rows this cuts the requested candidate capacity from 19610 to 10 entries, about 306 KiB saved per search on this ABI. This is a storage bound for one vector, not a measured process RSS reduction. The single-graph fast path, exact fallback and score/ID ordering are unchanged.

## What changed under load

The updated [probe](../../../bench/hnsw_pressure.cpp) records concurrent read timings through drain. Control runs used the same probe with #180. Each entry gives 40K / 100K inserts. See control*, 40000.txt, 100000.txt and repeat* in this directory. Times are ms.

| Run | Reader p50 | Reader p95 | Scan and merge p50 with at least 12K pending | Worst write |
|---|---:|---:|---:|---:|
| Previous | 3.26 / 5.15 | 4.35 / 7.95 | 1.69 / 1.91 | 10.32 / 18.53 |
| Bounded | 3.39 / 5.01 | 5.56 / 8.41 | 1.66 / 1.90 | 14.38 / 18.55 |
| Bounded repeat | 3.50 / 5.37 | 4.73 / 8.79 | 1.65 / 1.86 | 10.44 / 19.39 |

The memory bound is the reason to keep this change. There is no consistent read speedup. An isolated [diagnostic](scan.txt) used one CPU and the packed blocks with k=10, 50 warmups and 300 queries from the same data. Columns are implementation (0 previous, 1 bounded), dimension, pending rows, p50 and p95 microseconds and a checksum of IDs and score bits. All six checksums matched. The previous path was faster in several cases including the smallest synthetic scan. The stress reader is a repeated probe at changing occupancy, so these distributions are not a fixed-load service SLA.

## Market results

Same [100K comparison setup](../1/README.md) and CPU sets. Embedded MoolBase versus Qdrant 1.20.4 server time at efSearch 192 on [GloVe](real.json) gave 0.85 versus 3.30 ms p50 at 96.52% recall@10 for each. On [synthetic](syn.json) at efSearch 2048, p50 was 15.36 versus 52.28 ms with 98.40% versus 98.05% recall. The first post-write queries took 3.42 / 1.45 ms synthetic / GloVe. All replacement lookups passed. Search effort 192 gave 43.21% to 43.26% and 96.52% to 96.53% recall before and after the update.

Exact Flat queries were faster than the highest graph effort at 100K. The [five alternating pairs](faiss.json) use the [exact CPU protocol](../../faiss-phase2/README.md) on CPU 0. Both engines returned the full reference top ten on all 1000 synthetic queries. Median p50 was 9.26 ms MoolBase versus 8.65 ms FAISS IndexFlatIP. Median throughput was 105.3 versus 99.9 QPS, with peak RSS 332 versus 199 MiB. The database stores nodes as well as the index. Next, check if fewer conversions in the exact scan can reduce median latency without changing a single returned score.

Passed 278 CTest executions across four configurations, pilot, package, production FAISS, LeakSanitizer and fsync-enabled recovery in both directions against #179.
