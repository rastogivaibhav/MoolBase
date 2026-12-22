# Cycle 1 — pace after scaling the indexer

The previous policy paced at 50% pending occupancy. The third background thread was eligible at 67%, but the previous 100K control peaked at 15,744 of 24,576 rows (64%). Start pacing at 75% and reach the measured drain interval at 87.5%. The 70 ms voluntary delay cap and the hard capacity limit are unchanged. Waiting for actual space can exceed 70 ms.

## Write pressure

Each run started from 60K GloVe vectors and acknowledged batches of 100 inserts with an immediate ID check and a concurrent reader. The [control log](control.txt) uses 3 for the unpaced build f77559d and 4 for the paced build fa8b918. These are direct index timings, excluding DB locks and WAL. Each table cell gives 40K / 100K.

| Policy | Median ms | p95 ms | Maximum ms | Peak pending rows |
|---|---:|---:|---:|---:|
| Unpaced | 1.68 / 1.76 | 3.29 / 23.72 | 8.47 / 45.20 | 24420 / 24576 |
| Previous | 5.79 / 8.46 | 9.56 / 13.32 | 13.78 / 16.95 | 15492 / 15744 |
| Later pacing | 1.55 / 3.33 | 7.40 / 11.26 | 12.30 / 17.63 | 19448 / 19896 |
| Later pacing, reverse burst order | 1.71 / 3.65 | 7.51 / 13.32 | 10.43 / 25.73 | 19800 / 19800 |

All four new bursts stayed below the 100 ms target. The later policy retains a higher 100K median than unpaced writes while improving the 100K p95. It increases the number of pending rows that searches must scan. Next, measure and reduce candidate materialization under pressure. See the per-burst logs for acknowledgement and drain times.

## Market comparison

The [synthetic](syn.json) and [GloVe](real.json) sweeps compared 100K records with Qdrant 1.20.4. At efSearch 2048 on synthetic data both achieved recall@10 of 98.15% with p50 of 18.19 ms embedded and 45.97 ms Qdrant server time. On GloVe at 192, recall was 96.64% / 96.48% and p50 was 0.65 / 3.09 ms. The embedded call and server timer have different boundaries. Engine processes shared a WSL host with disjoint CPU sets. Each effort setting is a single sweep. Avoid generalizing these timings to service throughput.

First post-update queries took 3.34 / 3.55 ms on synthetic / GloVe. The GloVe sample missed the earlier 1.96 ms target. All 100 replacements ranked first on both datasets. Post-update recall was 42.65% / 96.65% at 192, within 0.05 percentage points of the pre-update values. No high-recall claim for synthetic at this setting.

Follow the [existing commands](../../hnsw-paced-writes/README.md). CPU sets were 0,2,4,6 for synthetic, 8,10,12,14 for GloVe, and 16–19 for Qdrant and separate pressure tests. Timed comparisons used fsync off. Recovery was verified separately with fsync enabled.
