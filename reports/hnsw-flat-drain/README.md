# Bounded flat segments and single-query FAISS at 100K

The two first queries and the 20K write burst met their targets on the final run. A 40K burst exceeded the queue capacity and stalled for 416 ms. The queue moves work past acknowledgement and does not guarantee bounded write latency.

## 100-row replacements

Each pair gives synthetic 384D / GloVe 100D in ms. Both datasets used 100K live vectors, cosine, efSearch 192 and fsync off. Files syn-N.json and real-N.json contain the full Flat, HNSW and Qdrant 1.20.4 comparisons with corpus and executable hashes.

| Step | Commit | Write | Immediate query | Commit start to observed publication |
|---|---|---:|---:|---:|
| 1 profile | ca8b755 | 13.90 / 10.84 | 6.47 / 11.96 | 30.46 / 43.41 |
| 2 serial ID translation and local mask | fa4057c | 14.44 / 14.56 | 3.59 / 2.81 | 27.98 / 29.08 |
| 3 queued flat segments | de6623a | 13.92 / 8.56 | 3.70 / 2.60 | 24.26 / 20.67 |
| 4 conversion budget | 50d7757 | 13.19 / 8.19 | 4.18 / 1.56 | 22.08 / 22.90 |

The target was at most 110% of the [earlier first queries](../hnsw-writes/README.md), or 4.33 / 1.96 ms. Each is a single observation on a shared WSL host. All eight immediate probes found ID 100000 first with 100 rows still buffered. All eight post-publication checks found 100/100 replacements at rank one. Final held-out recall@10 before and after the update was 43.18% to 43.20% and 96.52% to 96.53%. Parallel builds vary. No reduction in search effort was used.

The paired profile rotates four modes across 64 held-out queries after publication. Only the discarded traversal of the graph with retired IDs is timed. Normal filtered results are always recomputed. On GloVe, filtered medians at one / four threads were 0.95 / 15.22 ms initially and 1.12 / 1.18 ms finally. Synthetic was 4.04 / 4.03 ms initially and 2.51 / 2.54 finally. FAISS already traverses one query serially. Direct slot translation avoids the parallel IDMap output loop. Filtering uses a slot bitmap. The measurements do not isolate cold-start costs.

## Direct index stress

The 80K to 100K GloVe test submitted 200 batches of 100, checked the last ID at rank one immediately after each batch and ran a concurrent reader. Stress-N and repeat-N text files record timings and capacity waits. The repeats ran sequentially after the comparisons.

| Step | First maximum ms | Repeat p95 ms | Repeat maximum ms | Repeat sampled peak rows | Repeat acknowledgement / additional drain s |
|---|---:|---:|---:|---:|---:|
| 1 | 1130.72 | 2.27 | 401.92 | 8000 | 1.92 / 0.53 |
| 2 | 456.40 | 2.63 | 381.04 | 8000 | 1.57 / 0.80 |
| 3 | 8.61 | 2.57 | 4.75 | 18500 | 0.65 / 1.94 |
| 4 | 7.18 | 2.18 | 7.24 | 19200 | 0.55 / 2.68 |

The [longer run](long.txt) started at 60K and used 400 batches. It sampled 24000 pending rows, took 2.53 s through acknowledgement and 7.21 s more to drain. Three batches exceeded 100 ms. Capacity waiting accounted for 413.16 of the worst 415.50 ms. The direct index test excludes WAL and database locks. Under pressure a database writer can still wait while holding the database lock.

The original active and frozen SIMD blocks can now spill into up to four additional 4096-row blocks, capped at 32 MiB of additional logical vector payload per index plus allocation and metadata overhead. Both workers share one background FAISS insertion permit per index, released every 128 rows. Each segment stays exactly searchable until atomic publication. Very large single commits remain synchronous. Storage is unchanged. Recompile concrete C++ index consumers.

A separate GloVe churn run removed 12500 IDs and added 100. All 1374 concurrent probes returned live IDs. Publication took 29.66 s with 87600 slots, 96.8% recall@10 and 100/100 additions at rank one.

## Verification and reproduction

Use the [Phase 3B commands](../hnsw-phase3b/README.md), [pressure probe](../hnsw-drain/README.md) and [churn command](../hnsw-updates/README.md) at each listed commit. The input data and exact reference IDs were reused after checking corpus hashes. MoolBase used CPUs 0,2,4,6 for synthetic and 8,10,12,14 for GloVe. Qdrant and the separate pressure probes used 16–19. Some builds, tests and engine comparisons overlapped. Step 2 synthetic HNSW restarted from a fresh database after interruption. For the longer probe change the initial count and offset to 60000, append 40000 rows in 400 batches and read sorted samples 199 and 379.

Passed 62 FAISS, 61 default, 75 cognition and 80 extended CTest executions, the production FAISS test, LeakSanitizer, pilot contract and package verification. Separate fsync-enabled clean-close and WAL-only cross-version tests passed in both directions against #177.
