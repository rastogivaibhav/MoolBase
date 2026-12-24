# HNSW updates at 100K

The first search after a 100-row replacement no longer rebuilds the graph. Some work moves to the write. Counting the write and the next search together, the synthetic run went from 136.31 s to 1.22 s and GloVe went from 18.17 s to 0.25 s between steps 1 and 4. The first search after opening a database still constructs the graph.

## MoolBase FAISS results

Each row links to the full Flat, FAISS and Qdrant comparison, including all eight search settings, HTTP timing and memory. Recall is top-10 set overlap at efSearch 192 over 1,000 held-out queries, before and after the replacement. Before updates the reference is the independent cosine scan. After updates it is the updated Flat index. All engines returned all 100 replacements at rank one on self-queries in every run.

| Step | Dataset | Write ms | First query ms | Recall before / after | Peak MiB through first query |
|---|---|---:|---:|---:|---:|
| 1 Ownership | [Synthetic](syn-1.json) | 7.94 | 136305.00 | 42.28% / 42.03% | 836 |
| 2 Insert | [Synthetic](syn-2.json) | 14.31 | 162373.06 | 43.28% / 42.66% | 836 |
| 3 Tombstones | [Synthetic](syn-3.json) | 1313.27 | 4.35 | 42.25% / 42.25% | 659 |
| 4 Compaction | [Synthetic](syn-4.json) | 1217.17 | 4.81 | 42.16% / 42.17% | 664 |
| 1 Ownership | [GloVe](real-1.json) | 4.94 | 18163.35 | 96.45% / 96.58% | 292 |
| 2 Insert | [GloVe](real-2.json) | 4.10 | 16377.90 | 96.62% / 96.37% | 293 |
| 3 Tombstones | [GloVe](real-3.json) | 211.33 | 1.19 | 96.45% / 96.45% | 223 |
| 4 Compaction | [GloVe](real-4.json) | 252.74 | 1.16 | 96.54% / 96.53% | 228 |

Step 2 accelerates new IDs. A mixed batch still invalidated the graph until step 3. From step 2 onward the driver also appends one row after all fixed-size measurements. Step 4's append and subsequent lookup took 5.02 and 1.73 ms on synthetic data, 2.31 and 1.81 ms on GloVe. Step 1 fixed graph ownership. Peak RSS still includes the old and replacement graphs while both exist. LeakSanitizer passed repeated replacements and destruction.

## Compaction under load

The small update does not trigger compaction. The worker starts when retired slots reach the larger of 256 and one eighth of the live count. Each index has at most one worker, one pending request and a replay buffer capped at 4,096 distinct IDs per drain. Overflow discards the candidate and requests a fresh snapshot. Only a fully caught-up graph can replace the live one under the index lock. The existing graph and its replacement coexist during construction. Sustained churn can delay reclamation.

A separate direct-index GloVe run removed 12,500 of 100,000 rows and added 100. Mutations finished in 92.79 ms. The new graph became visible 19.48 s after mutations began. All 909 concurrent probes returned ten live IDs. The compacted graph had 87,600 slots, retrieved 100/100 added rows at rank one and achieved 96.50% recall over 200 held-out probes against Flat.

## Reproduction and limits

Use the [Phase 3B build and run instructions](../hnsw-phase3b/README.md) at commits ede26aa, 9b82e45, 44c1575 and 89d02d1 respectively. Each step used the same corpus and Qdrant binary hashes as Phase 3B. We reused the unchanged pre-update reference IDs and ran fresh engine processes. The synthetic MoolBase processes used logical CPUs 0,2,4,6 and Qdrant used 8,10,12,14 concurrently. GloVe used 16–19 sequentially per engine. Regression builds shared the host. Timings are single observations with varying load and parallel graph construction. They do not establish a cross-engine speed ranking or identical approximate recall. Synthetic recall at this effort remains low.

After the final run, use the generated GloVe file for the independent compaction check.

```bash
taskset -c 0,2,4,6 "$exe" sweep churn "$work/real/data" 100 100000 -
```

The index is derived entirely from live nodes. There is no WAL, checkpoint or storage format change. Recompile consumers embedding the concrete C++ FAISS index because its in-memory layout changed.
