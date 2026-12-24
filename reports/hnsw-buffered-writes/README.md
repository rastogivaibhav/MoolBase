# Buffered HNSW writes at 100K

The two runs replaced 100 rows in a warm MoolBase FAISS index. Committed rows participate in exact search immediately. One worker builds immutable HNSW segments, then publishes them under the index lock. The first query ran immediately after acknowledgement. The runner waited for the buffer to empty and verified 100 new graph slots before checking all replacements and measuring held-out recall.

| Corpus | Previous write ms | Buffered write ms | First query ms, previous → buffered | Publication ms from commit start | Recall@10 before → after |
|---|---:|---:|---:|---:|---:|
| [Synthetic 384D](syn.json) | 766.92 | 13.56 | 3.93 → 18.69 | 47.22 | 42.98% → 43.01% |
| [GloVe 100D](real.json) | 84.79 | 17.01 | 1.78 → 7.05 | 42.23 | 96.50% → 96.50% |

Both immediate queries found the first replacement at rank one. After publication all 100 self-lookups passed in each corpus. The JSON files also contain the full search-effort sweeps, Flat and Qdrant comparisons and input hashes. Publication times include the immediate search and polling. First queries were slower than in [the previous runs](../hnsw-writes/README.md). These are single observations on a shared host. Synthetic graph construction took 613 seconds, versus 194 seconds previously. The timings cannot isolate the effect of buffering on read latency.

## Limits and stress checks

- The exact buffer holds up to 4,096 distinct vectors per index. Writes wait for room before applying a batch. A larger individual batch builds a segment synchronously. Waiting can hold the database write lock and delay other operations. The worker coalesces small writes for up to 5 ms and merges smaller tiers, keeping at most eight graphs. Old IDs are masked during updates, including writes racing a build. Index state remains derived from committed nodes. Recovery and initial loading retain lazy first-search construction.
- A separate direct-index stress probe loaded the first 80K GloVe records, then submitted 200 batches of 100 additional vectors with a concurrent reader. All 200 immediate checks of each batch's last ID passed. The reader completed 1,879 searches with ten unique in-range IDs each. Peak sampled occupancy was 4,000. Median and p95 insertion times were 2.26 and 6.43 ms, but nine batches exceeded 10 ms and the longest waited 11.96 seconds. Acknowledgements and probes took 19.40 seconds, followed by 1.43 seconds to drain. This tests the index directly, excluding WAL and database lock contention.
- The GloVe churn test deleted 12,500 rows and inserted 100. The compacted graph contained 87,600 slots after 104.12 seconds. All 4,314 concurrent probes returned live IDs. Recall was 96.75% over 200 held-out queries and 100/100 new vectors were found at rank one.

## Reproduce

Use the [Phase 3B commands](../hnsw-phase3b/README.md) at fa9c9d9 and the [churn command](../hnsw-updates/README.md). The same reference IDs, corpus hashes and Qdrant binary as #175 were used. Synthetic MoolBase ran on logical CPUs 0,2,4,6 and Qdrant on 8,10,12,14. GloVe ran sequentially on CPUs 16–19. Builds and other tests shared the host. Timed writes used fsync off. Separate tests verified fsync-enabled restart, clean close and WAL-only recovery in both directions with #175. No durable layout changed. Consumers embedding the concrete C++ FAISS index should recompile.
