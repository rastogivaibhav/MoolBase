# Flat vector memory at 100K records

Parent engine bdc9ea7 (#182). The intervening #183 only adds tests. The duplicate 100,000 × 384 × 4 byte payload alone cost 146.5 MiB. Live flat nodes now use index-owned rows. Under the database lock, callers read spans or receive independent copies. Deletion reserves space before WAL commit and preserves retired data for snapshots. Recovery still decodes ordinary nodes before rebuilding. Peak memory during recovery and workloads retaining many retired versions can therefore differ from ingestion.

The flat index grows in cache-aligned blocks of up to 8,192 rows and 16 MiB of reserved capacity (or a single larger row). This avoids a full-corpus allocation and copy at growth boundaries. On Linux, complete 2 MiB regions request transparent huge pages. The host may decline. There is no dependency on a preallocated huge page pool. Virtual reservation, alignment overhead and RSS for small databases can rise. Benchmark results apply to this Linux host only. A smaller block prototype and a prefetch variant both showed higher paired median latency, so neither was retained. The concrete C++ index layout changed, so rebuild direct consumers. No file format, public method signature, scoring arithmetic or HNSW policy change.

## Memory and latency

[Five alternating Phase 2 pairs](faiss.json), 100K synthetic 384D vectors, 200 queries each, one CPU. Median of trial statistics. Both engines matched every reference top ten.

Engine | Peak MiB | Query RSS MiB | p50 / p95 / p99 ms | QPS
---|---:|---:|---|---:
MoolBase Flat | 185.0 | 185.0 | 6.65 / 8.51 / 13.42 | 143.0
FAISS IndexFlatIP | 199.4 | 154.0 | 7.30 / 12.09 / 13.76 | 122.1

[Separate RSS probe](profile.json) sampled Linux process status at the first and hundredth emitted queries. The parent held 331.7 MiB. The candidate saves about 147 MiB (44%). FAISS released temporary loading allocations and retained about 31 MiB less than MoolBase. The Phase 2 driver streams batches of 100, and measures each engine in a fresh process. RSS includes runtime, allocator and driver overhead. Only MoolBase retains full database state. This comparison does not isolate allocator bytes or establish general memory superiority.

The [first six pairs](ordered.json) showed p50 6.76 → 6.95 ms, p95 10.86 → 10.67 and p99 12.85 → 12.35. The first query set occurred twice. The [balanced repeat](repeat.json) ran each of five offsets in both orders. Median trial p50 was 7.70 → 7.20 ms, p95 12.81 → 12.32 ms, p99 13.71 → 14.24 ms and throughput 119.8 → 128.8 queries/s. All 2,000 ordered top tens matched the parent across 1,000 distinct queries. Memory improvements were consistent. Changes in p50 and p99 reversed sign across runs. These shared-host observations do not establish a latency guarantee, particularly at p99. Repeat on isolated hardware before making a tail-latency claim.

## Other checks

[100K synthetic](synthetic.json) and [100K GloVe](glove.json) matched the independent exact reference throughout, including replacements. Flat build peaks were 185.0 and 76.1 MiB. All three engines ranked all 100 replacements first in each dataset.

On synthetic at efSearch 2048, MoolBase HNSW reached 98.35% recall at 25.42 ms median versus Qdrant 98.35% at 48.73 ms. At ef 192 synthetic recall was only 43.29% versus 42.87%. On GloVe at ef 192 the results were 96.59% at 0.60 ms versus 96.48% at 1.38 ms. Embedded and server timers differ. These sweeps shared the host on disjoint CPU sets. First HNSW queries after updates took 3.41 and 2.41 ms against earlier targets of 4.33 and 1.96 ms respectively. The change targets flat search only.

Passed 62 FAISS, 61 default, 75 cognition and 80 extended CTest executions, production FAISS tests, LeakSanitizer, pilot contract and package installation. Separate fsync-enabled tests read clean-close and WAL-only flat databases in both directions against #182. Timed loads disable commit fsync.

## Reproduction

Use the [Phase 2 build](../faiss-phase2/README.md) for both revisions with the same compiler flags and CPU FAISS 1.9.0. These measurements used WSL Linux, GCC, AVX2/FMA/F16C, the HNSW sweep build of the core and the Phase 2 driver. With the two absolute executable paths and a fresh output directory, run from the repository root.

```bash
taskset -c 0 python3 scripts/run_faiss_baseline.py "$candidate" "$out/pairs"
taskset -c 0 python3 scripts/profile_flat_memory.py "$parent" "$candidate" > "$out/profile.json"
taskset -c 0 python3 scripts/compare_flat_revisions.py "$parent" "$candidate" "$out/repeat.json"
```

For Qdrant 1.20.4 follow the [previous sweep procedure](../hnsw-paced-writes/README.md) with four threads on CPUs 0,2,4,6 for synthetic and 8,10,12,14 for GloVe. Use CPUs 16–19 for Qdrant. Corpus hashes and per-effort results are in the linked JSON files.
