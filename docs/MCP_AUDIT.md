# Local MCP audit and issue drafts

Date: 2026-12-28. Source: working tree at `9078016` plus uncommitted changes. Findings come from reading code and docs. Nothing here was filed, benchmarked or reproduced live.

The installed 0.4.3 package does not include the uncommitted exact-code matching and batched recall.

## Status on 2026-12-28

Implemented and tested in the source tree (uncommitted, unreleased): issues 1 to 8 and 10, the local side of issue 9, engine-level filtered search, and the old-snapshot cosine cutoff. The sections below describe the state **before** that work.

The five proposed FAISS changes are also implemented and tested: filtering during traversal, the small-data threshold, graph caching, configurable HNSW settings and one fewer vector copy (see `docs/VECTOR_INDEX.md`). Quantization was not added. The default `efSearch` was raised from 192 to 512 to pass the 0.95 recall gate on 20,000 random 384-dimensional vectors. The Windows build and tests have not run on the final code. The observations about the exclusive lock on first search and about `causal_search` are unchanged. The comparison below describes the code as audited, before these changes.

## Surface today

- Local backend, 8 tools: `remember`, `recall`, `get_memory`, `revise`, `history`, `link`, `save_view`, `catalog`.
- HTTP backend (`moolbase mcp --backend http`): `remember` and `recall` only.
- Read-only, destructive and idempotent tool hints are already declared (`moolbase_installer/memory.py`).
- Local `recall` uses `vector_search` over hashed bag-of-words vectors. It has no semantic embeddings.
- Missing over MCP: delete, backup, validate, export, cursor pagination, unlink.

## Issues, in priority order

### 1. Add `forget`
- Problem: stored text cannot be removed through MCP. The HTTP API documents no delete route either.
- Notes: `GrapheneDB::delete_node` appends a delete record, so text stays in the WAL until `compact()`. Revisions are separate nodes. Existing backups keep the text.
- Done when: every revision is deleted atomically (`put_batch` with `delete_node_ids` is a candidate), the store is compacted, and a test finds no trace of the text in the database files.

### 2. Compact the local store's WAL
- Problem: `wal_rotate_bytes` defaults to 0, and the local adapter neither sets it nor calls `compact()`. Each call reopens the database and replays the whole log.
- Done when: the adapter sets a rotation threshold or compacts, and call latency is measured before and after.

### 3. `remember` after `revise`
- Problem (from code, not reproduced): saving a revised memory's original text returns the old ID as `replayed`. The current text stays the revised one.
- Done when: a test reproduces it, and the behavior is either changed or documented.

### 4. Backup and validation commands
- Problem: the local CLI and MCP expose neither. `doctor` only runs a search. Native `backup()` and `validate()` exist.
- Done when: `moolbase backup <dir>` and `moolbase validate` work on a local store.

### 5. Cursor pagination
- Problem: `recall` stops at 10, `history` at 20, `catalog` truncates at 100.
- Done when: results beyond one page are reachable and tested.

### 6. Export
- Done when: a workspace exports to JSON and imports into a new workspace.

### 7. Unlink and view removal
- Problem: links cannot be removed, and saved views cannot be changed or removed.
- Notes: there is no `delete_edge`, so unlink needs an engine change and a new WAL record. View removal can use `delete_node`.

### 8. Write audit log
- Done when: each MCP write logs time, tool, workspace and ID, with no note text.

### 9. Health tool
- Done when: it reports store status, counts and a validation result.

### 10. Semantic retrieval (later)
- Done when: an optional embedding source can replace the bag-of-words vectors.

## Open questions

- Should `forget` leave a tombstone holding only the ID?
- Is an audit log of IDs and tool names acceptable?

## Vector index: FAISS compared with Qdrant

From reading `include/graphene/faiss_index.hpp`, `src/db.cpp`, `docs/VECTOR_INDEX.md` and Qdrant's public docs. No recall or latency benchmark was run.

### What runs

- `Auto` selects a KD-tree for dimensions up to 32 and an exact flat scan above that. It never selects FAISS.
- FAISS needs `GRAPHENEDB_USE_FAISS=ON` (off by default) and `vector_index_kind = Faiss`.
- The local store is 256-dimensional and uses the flat scan. Keep it: the adapter reopens the database on every call, so an HNSW graph would be rebuilt each time.

### Comparison

| Area | MoolBase FAISS | Qdrant | Assessment |
|---|---|---|---|
| Similarity | Normalized inner product | Cosine works the same way | Correct |
| Graph settings | `M=32`, `efConstruction=128`, `efSearch=192`, fixed | `m=16` by default, search `ef` per query | Make configurable |
| Writes | Exact buffer, up to 8 graphs, background merging | Segments plus optimizer | Reasonable |
| Deletes | Masked, rebuilt at about 12.5% (minimum 256) | Marked, rebuilt at 20% by default | Reasonable |
| Small data | Always builds HNSW | No HNSW below a size threshold | Add a threshold |
| Filtering | None in the index, callers filter afterwards | Filters during graph traversal | Largest gap |
| Persistence | Rebuilt on first search after open | Stored on disk | Slow first query at scale |
| Memory | About three copies of each vector | On-disk storage and quantization available | Reduce copies |

Other observations:

- The first search builds the whole graph while holding the index's exclusive lock.
- `causal_search` does not call the vector index. It narrows candidates by signature and can fall back to scanning every node.
- `vector_search` on an old snapshot drops results with cosine below -0.5. Current-snapshot search does not.

### Proposed work, in order

1. Filtered search inside the index.
2. A small-data threshold below which the flat scan is used.
3. Index persistence.
4. Configurable `M`, `efConstruction` and `efSearch`.
5. Fewer vector copies, then quantization if memory still matters.

Before and after each change, run `graphenedb_vector_index_recall_bench` (see `docs/VECTOR_INDEX.md`).

Qdrant sources: [optimizer](https://qdrant.tech/documentation/ops-optimization/optimizer/), [HNSW course](https://qdrant.tech/course/essentials/day-2/what-is-hnsw/), [tuning guide](https://qdrant.tech/documentation/search-tuning/before-tuning-a-qdrant-collection/).
