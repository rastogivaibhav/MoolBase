# Cycle 3 — exact cosine screening

[Cycle 2](../2/README.md) found exact scans competitive with high-effort HNSW. This experiment screens unlikely winners using AVX2 float arithmetic and conservatively rescans contenders in the original scalar order. No change to HNSW, disk format or public contracts.

## Paired evidence

[Replay](replay.txt) on one WSL CPU, parent / candidate / candidate / parent, 100K rows, five warmups and 1,000 measured queries per process. All 10,000 ordered ID and double score pairs per dataset matched byte for byte between the final outputs. Mean of two process medians fell from 3.22 to 2.38 ms on GloVe and 10.00 to 8.71 ms on synthetic. Synthetic results overlap. In a separate [end-to-end comparison](ordered.json) alternating order across four 200-query pairs, all 800 ordered results matched and three pairs improved. Median of process medians fell from 8.18 to 7.90 ms. Keep the screen for the repeatable GloVe benefit. These are shared-host observations.

Use the [Phase 3B](../../hnsw-paced-writes/README.md) float32 data files with 100K base rows, 100 replacements and at least 1,005 queries. From the candidate checkout with the parent checked out at $parent, run the following for each dataset with dim 100 or 384 and data set to the corresponding file path.

```bash
set -eu
for i in 2 3; do
  inc=include
  if [ "$i" = 2 ]; then inc="$parent/include"; fi
  g++ -O3 -std=c++20 -mavx2 -mfma -mf16c -I"$inc" bench/flat_replay.cpp -o "replay$i"
done
for i in 2 3 3 2; do taskset -c 0 "./replay$i" "$dim" "$data" "$i.bin"; done
cmp 2.bin 3.bin
```

## Market comparisons

[FAISS protocol](../../faiss-phase2/README.md), [five alternating pairs](faiss.json), 100K × 384, one CPU, 200 queries per trial. Both matched every reference top ten. Median trial statistics follow.

Engine | p50 / p95 / p99 ms | QPS | peak MiB
---|---|---|---
MoolBase | 7.29 / 11.50 / 12.31 | 129.2 | 331.7
FAISS FlatIP | 7.19 / 10.86 / 12.65 | 121.3 | 199.3

MoolBase trails on median and p95 despite higher throughput. Next measure how much peak memory comes from duplicate vector ownership before changing storage.

100K HNSW, embedded calls versus Qdrant 1.20.4 server timing. Different timing boundaries limit direct comparisons.

Dataset | efSearch | MoolBase recall@10 / p50 ms | Qdrant recall@10 / p50 ms
---|---|---|---
[Synthetic](syn.json) | 2048 | 98.55% / 18.77 | 97.95% / 48.20
[GloVe](real.json) | 192 | 96.56% / 0.68 | 96.52% / 3.11

At ef 192 synthetic recall was only 42.98% vs 43.26%. At ef 16384 Qdrant won on both datasets (104.56 vs 220.37 ms synthetic and 58.53 vs 335.44 ms GloVe). Exact MoolBase scans took 16.52 and 2.59 ms respectively in these sweeps. First queries after updates took 2.99 and 1.48 ms, below 4.33 and 1.96 ms targets. Writes took 12.18 and 6.36 ms and publication took 26.08 and 16.13 ms. Post-update recall at ef 192 was 43.00% and 96.57%. All 100 replacements ranked first in each sweep.

## Direct pressure

Same setup as cycle 2, 60K initial rows, batches of 100 with concurrent drain. All batches below 100 ms. This excludes WAL and database locking. Timed database comparisons disable fsync.

Burst | p50 / p95 / max ms | peak pending | ack / drain s
---|---|---|---
[40K](40000.txt) | 1.67 / 8.77 / 12.04 | 19280 | 2.31 / 2.76
[repeat](repeat40000.txt) | 1.62 / 9.68 / 13.42 | 19544 | 2.41 / 2.60
[100K](100000.txt) | 3.14 / 10.96 / 16.71 | 19800 | 9.19 / 4.62
[repeat](repeat100000.txt) | 3.28 / 10.04 / 19.13 | 19568 | 8.64 / 4.63

Passed 278 CTest executions across four builds, pilot contract, package install, FAISS direct tests, LeakSanitizer and separate fsync-enabled clean-close and WAL-only recovery in both directions against #179. Additional scalar comparisons passed at dimensions 65535, 65536 and 65537.
