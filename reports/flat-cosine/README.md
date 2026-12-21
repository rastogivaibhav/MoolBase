# Native flat cosine search at 100K

Each step repeats the [phase 2 protocol](../faiss-phase2/README.md) on the same host with the same FAISS library, flags, synthetic corpus and 1,000 queries. Each row reports the median of five paired trials. The baseline is the original phase 2 run. All engines matched every reference top-10 set in every trial.

| Cumulative change | Commit | MoolBase QPS | FAISS QPS | MoolBase p50 / p95 / p99 ms | MoolBase peak RSS MiB |
|---|---|---:|---:|---|---:|
| [Original](../faiss-phase2/merged.json) | 7d66e8d | 23.40 | 154.86 | 42.41 / 45.35 / 48.82 | 331.6 |
| [Cached norms](step1.json) | 3b5e8ee | 29.42 | 128.30 | 33.59 / 38.71 / 45.92 | 333.1 |
| [Contiguous rows](step2.json) | 354623e | 35.01 | 149.96 | 28.28 / 30.40 / 31.08 | 330.7 |
| [AVX2 screening](step3.json) | 57142ae | 150.49 | 151.29 | 6.48 / 7.59 / 8.33 | 330.7 |

MoolBase throughput rose 6.43× over the historical baseline. FAISS throughput also varied between runs. In the final comparison MoolBase trailed by 0.5% in throughput, with higher p95 (7.59 vs 7.17 ms) and peak process memory (330.7 vs 198.3 MiB). The embedded database includes node storage alongside its index. These results cover single-threaded warm reads only.

The AVX2 path screens candidates using double-precision partial sums. Candidates within the rounding margin of the heap cutoff are scored in the original scalar order, including ties. Workloads with many near ties may see smaller gains. Runtime dispatch is available on GCC/Clang x86-64 with AVX2. Other builds retain scalar scoring with cached norms and contiguous storage. Index state is rebuilt from existing records. Direct C++ users embedding the concrete FlatVectorIndex class should recompile because its private layout changed.

To repeat, check out each commit and follow the linked protocol with a fresh output directory for each step. The flat index regression test compares exact scores and IDs against the original calculation on unnormalized inputs, including near ties, replacements and swap removals.
