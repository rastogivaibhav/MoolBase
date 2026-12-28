# Vector Index Boundary

GrapheneDB has a pluggable vector-index boundary:

```cpp
class VectorIndex {
public:
  virtual Status add(uint32_t id, const std::vector<float>& vector) = 0;
  virtual Status remove(uint32_t id) = 0;
  virtual std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const = 0;
  virtual const char* name() const = 0;
};
```

`DBOptions::vector_index_kind` selects the current index:

| Kind | Behavior |
|---|---|
| `VectorIndexKind::Auto` | Uses KD-tree for dimensions `<= 32`, flat index for higher-dimensional embeddings. |
| `VectorIndexKind::Flat` | Exact in-memory cosine scan. Good as the correctness baseline. |
| `VectorIndexKind::KDTree` | In-memory KD-tree over normalized vectors. Useful for small-dimensional examples and tests. |
| `VectorIndexKind::Faiss` | FAISS-backed HNSW over normalized vectors when GrapheneDB is compiled with `GRAPHENEDB_USE_FAISS=ON`. |

`inspect()` reports both:

```text
vector_index_requested=auto
vector_index=flat
```

or the resolved index selected for the open database.

The CLI exposes the same policy:

```bash
graphenedb_cli inspect /path/to/db 384 --vector-index flat --json
graphenedb_cli inspect /path/to/db 384 --vector-index faiss --json
graphenedb_cli search /path/to/db 384 0.1,0.2,... 131074 --vector-index kdtree
```

## Filtered search

`GrapheneDB::vector_search_filtered(query, k, filter, snapshot)` returns the best `k` visible nodes that the filter accepts. The flat index applies the filter during its scan. FAISS applies it during graph traversal; when the matching rows number at most `faiss_exact_threshold` or a sixteenth of the index, it scans just those rows exactly. The KD-tree widens its candidate window until `k` rows pass or the index is exhausted, so a very selective filter there can cost a full search. Every filtered search evaluates the filter over the rows first. The filter runs under the database read lock and must not call back into the database.

## FAISS settings (unreleased)

| `DBOptions` field | Default | Meaning |
|---|---:|---|
| `faiss_m` | 32 | HNSW links per node, 4 to 128. |
| `faiss_ef_construction` | 128 | Candidate list while building. |
| `faiss_ef_search` | 512 | Candidate list while searching. Raise it for recall, at the cost of latency. |
| `faiss_exact_threshold` | 4096 | With fewer rows than this and no graph yet, search scans exactly. |
| `persist_vector_index` | true | Save built graphs on close and reuse them on open. |

In a FAISS database the index holds the only unnormalized copy of each live vector, plus the normalized copy inside the graph.

The default rose from 192 to 512 because 192 missed the 0.95 recall gate on 20,000 random 384-dimensional vectors (200 queries, k=10): mean recall 0.856, against 0.99 at 512. It costs latency: in the 512 run, p95 was 5.2 ms against 3.1 ms for the exact flat scan, so at that size flat was both faster and exact. Random vectors are a hard case; measure with your own embeddings.

## Graph cache

`graphene.hnsw` is a derived cache, never a source of truth. On open, each saved graph slot is used only if the loaded row still has the same value, and other rows are indexed as new writes. A file that fails its checksum or was built with a different dimension, `faiss_m` or `faiss_ef_construction` is ignored. Retired vectors are zeroed when it is saved, and every checkpoint removes it until the next close. After a crash, or a delete without compaction, an older cache can still contain the deleted vector until then.

The loaded graph is rejected unless every level, offset, neighbor and entry point is in range. FAISS still parses the file first, and the checksum is not a signature, so for a database directory from an untrusted source delete `graphene.hnsw` or set `persist_vector_index=false`.

## Current Limitation

Flat and KD-tree indexes are still rebuilt on open from node records, and a FAISS database without a usable cache rebuilds its graph on first search while holding the index lock. Enterprise GA still needs recall and latency evidence on target hardware, and a decision on whether the FAISS path is sufficient as the release backend.

## Recall Regression Gate

`graphenedb_vector_index_recall_bench` compares the configured vector index against exact flat search and reports mean recall@k, worst recall@k, and p95 latency for both paths.

Windows:

```powershell
.\scripts\run_vector_index_recall_bench.ps1 -Nodes 5000 -Queries 200 -Dim 32 -K 10 -Index auto -MinRecall 0.999
.\scripts\run_vector_index_recall_bench.ps1 -Nodes 5000 -Queries 200 -Dim 384 -K 10 -Index faiss -MinRecall 0.95
```

POSIX:

```bash
NODES=5000 QUERIES=200 DIM=32 K=10 INDEX=auto MIN_RECALL=0.999 scripts/run_vector_index_recall_bench.sh
NODES=5000 QUERIES=200 DIM=384 K=10 INDEX=faiss MIN_RECALL=0.95 scripts/run_vector_index_recall_bench.sh
```

Any future FAISS, HNSW, or DiskANN index must pass this recall gate and the larger storage/retrieval performance profile before it can be considered GA-ready.

The richer extraction-ingest and storage/retrieval benchmarks also accept explicit vector-index selection now, and the preview/enterprise evidence bundles should preserve both the requested and resolved index for those runs.
