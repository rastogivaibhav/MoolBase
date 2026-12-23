# Incremental HNSW publication and sustained writes

The final implementation met the 100 ms batch target on both measured burst sizes. This is an observed result on one machine, not a latency guarantee. Pacing increased median write time. The hard capacity limit can still block admission.

## Direct FAISS stress

The [pressure probe](../../bench/hnsw_pressure.cpp) seeded 60K normalized GloVe vectors and warmed HNSW. One writer appended distinct vectors in atomic batches of 100, checking the last ID at rank one immediately after each batch. A concurrent reader checked unique in-range IDs. The 40K and 100K bursts ended at 100K and 160K rows. All eight initial tests and eight sequential repeats drained successfully. This test excludes database and WAL costs. Other builds and tests overlapped some initial runs.

| Cumulative change | Initial max ms 40K / 100K | Repeat max ms 40K / 100K | Repeat p95 ms 40K / 100K |
|---|---:|---:|---:|
| 1. Publish prefixes b0b56e7 | 152.60 / 6103.98 | 34.44 / 2009.89 | 15.98 / 101.79 |
| 2. Prioritize flushes cd6527b | 629.02 / 588.48 | 53.96 / 85.94 | 37.18 / 59.76 |
| 3. Adaptive CPU f77559d | 50.24 / 67.28 | 9.36 / 41.01 | 2.93 / 25.42 |
| 4. Pace writes fa8b918 | 15.48 / 22.24 | 39.81 / 26.36 | 25.78 / 13.82 |

In the isolated 100K repeat, step 4 raised median batch latency from 1.77 to 8.89 ms versus step 3. Time through acknowledgement and immediate checks rose from 10.48 to 12.96 s, while additional drain time fell from 14.07 to 5.53 s. In the 40K repeat step 3 was faster, including drain. Peak sampled pending rows fell from 24576 to 15408 on the 100K repeat. The files named by burst size and step include per-batch timings above 10 ms. The room_ms field includes voluntary pacing as well as hard capacity waits. A drain requires all vectors in HNSW and no pending rows. Background compaction may continue.

## 100K search comparisons

Each pair is synthetic 384D / GloVe 100D in ms. All sweeps used a warm index, 100 replacements, fsync disabled and efSearch 192 for the immediate query and held-out recall. See syn-N.json and real-N.json for Flat, HNSW and Qdrant 1.20.4 sweeps, input hashes and profiles.

| Step | Write | First query | Start of commit to observed publication |
|---|---:|---:|---:|
| 1 | 21.47 / 25.77 | 7.08 / 3.40 | 32.51 / 50.86 |
| 2 | 9.13 / 4.87 | 2.95 / 2.06 | 20.81 / 17.86 |
| 3 | 20.92 / 15.36 | 3.54 / 2.63 | 31.22 / 36.02 |
| 4 | 15.60 / 8.63 | 3.72 / 1.85 | 29.31 / 22.30 |

All eight runs found the immediate ID and 100/100 replacement IDs at rank one after publication. Within the final build recall@10 went from 42.46% to 42.51% and 96.56% to 96.56%. Parallel builds vary. These small updates do not exercise a full 256-row prefix.

An additional [post-burst comparison](burst-recall.txt) ran the same pressure workload against #178 and #179. After the queue drained, a diagnostic used the first 1000 held-out vectors after five warmups from the GloVe test split and compared the returned IDs to the ten highest float64 cosine scores over all live rows. The 40K burst used five independent builds per version, alternating run order. Mean recall@10 was 98.798% on #178 and 98.784% on #179, with overlapping ranges (98.74–98.83% and 98.71–98.85%). The single 100K burst comparison measured 99.17% and 99.20% respectively. These observations do not establish exact parity.

The [churn run](churn.txt) removed 12500 IDs and added 100. All 1649 concurrent probes returned live IDs. Publication took 35.65 s and left 88038 slots for 87600 live IDs. Recall@10 was 96.6% and 100/100 additions ranked first.

## Implementation and reproduction

The worker clones immutable FAISS prefixes outside the publication lock. Snapshots are checked against live row identities before flat slots are reused. This adds temporary graph memory and copying. The existing exact row cap, retired-ID masking, cosine normalization and SIMD scan remain. Under pressure the worker combines up to four blocks and gives flushes priority unless compaction must free a graph slot. The per-index insertion permit allows one background FAISS addition at once with up to three OpenMP threads, subject to available processors and runtime configuration. Pacing starts above half occupancy and caps the voluntary wait at 70 ms. Database writers can hold the database lock while waiting.

Use the [Phase 3B setup](../hnsw-phase3b/README.md) and [pressure build](../hnsw-flat-drain/README.md). The same verified corpus and reference IDs were used for all sweeps. On WSL the synthetic engine used CPUs 0,2,4,6 and GloVe used 8,10,12,14. Qdrant and pressure tests used 16–19. Generate the extended stress file from the same GloVe source and run each burst in a separate process.

```bash
mkdir -p "$work/stress"
PYTHONPATH=scripts python3 -c 'from run_hnsw_baseline import prepare, Path; import sys; root=Path(sys.argv[1]); prepare(None, root/"stress", 160000, root/"glove.h5")' "$work"
for n in 40000 100000; do
  OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=4 taskset -c 16-19 "$work/pressure" "$n" "$work/stress/data"
done
```

Passed 62 FAISS, 61 default, 75 cognition and 80 extended CTest executions, production FAISS, LeakSanitizer, pilot contract and package verification. Separate fsync-enabled clean-close and WAL-only recovery tests passed in both directions against #178. No durable format change. Recompile direct concrete C++ index consumers.
