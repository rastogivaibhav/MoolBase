# Batched HNSW writes at 100K

MoolBase uses one FAISS insertion for a committed multi-node batch on a warm graph. The second change reserves space before graph construction for the vector store, HNSW arrays and ID maps. The target is 12.5% extra rows with a 32 MiB budget for the additional vector and estimated link slots. It does not guarantee allocation-free inserts. Actual neighbor counts vary, and FAISS can grow its buffers normally. New and compacted graphs use the same policy.

## Measurements

Each link contains the complete MoolBase Flat, FAISS and Qdrant comparison. The table shows MoolBase FAISS replacing 100 records and searching immediately. Recall@10 uses 1,000 held-out queries at efSearch 192 against exhaustive cosine before the update and Flat after it. Every run retrieved all 100 replacement vectors at rank one on self-queries.

| Corpus and stage | Batch ms | First query ms | Recall before / after | Peak MiB through first query |
|---|---:|---:|---:|---:|
| [Synthetic baseline](../hnsw-updates/syn-4.json) | 1217.17 | 4.81 | 42.16% / 42.17% | 664 |
| [Synthetic batch](syn-1.json) | 559.61 | 2.46 | 43.04% / 43.04% | 664 |
| [Synthetic batch + reserve](syn-2.json) | 766.92 | 3.93 | 42.64% / 42.66% | 662 |
| [GloVe baseline](../hnsw-updates/real-4.json) | 252.74 | 1.16 | 96.54% / 96.53% | 228 |
| [GloVe batch](real-1.json) | 156.59 | 2.01 | 96.54% / 96.53% | 228 |
| [GloVe batch + reserve](real-2.json) | 84.79 | 1.78 | 96.49% / 96.50% | 227 |

Compared with the historical #174 run, final batch latency fell 37% on synthetic data and 66.5% on GloVe. Relative to batching alone, the reservation run took 37% longer on synthetic data and 46% less time on GloVe. These are individual runs. Parallel graph builds, CPU load and timing noise limit attribution. Synthetic recall remains low at this search effort.

An [isolated synthetic HNSW repeat](synthetic-repeat.json) reversed the ranking. Reservation took 446.80 ms versus 1058.33 ms for batching alone. We ran the same binaries in reverse order on CPUs 0,2,4,6 without competing benchmarks or builds, reusing Flat results for post-update recall. Graph construction itself varied from 128 to 296 seconds. The incremental synthetic benefit of reservation remains uncertain.

## Reproduce

Follow the [Phase 3B protocol](../hnsw-phase3b/README.md) at f09f2ee for batching and 4e1fb90 for reservation. The two 100K corpora, reference IDs and Qdrant 1.20.4 executable came from the [previous benchmark](../hnsw-updates/README.md). Corpus and binary hashes were verified. Each step ran fresh engine instances and the complete eight-setting HNSW sweep. Synthetic MoolBase used logical CPUs 0,2,4,6 and Qdrant used 8,10,12,14. GloVe ran on 16–19. Regression builds shared the host during the second step.

The benchmark uses fsync off and measures in-process MoolBase writes. It cannot predict durable commit latency. WAL ordering, durable record layout and recovery are unchanged. Tests separately cover durable close, WAL-only recovery, ID reuse, batch rejection, compaction replay and reopening with either index.
