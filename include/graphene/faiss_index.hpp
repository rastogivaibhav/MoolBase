#pragma once

#include "graphene/vector_index.hpp"

#ifdef GRAPHENEDB_HAS_FAISS

#include <faiss/IndexFlatCodes.h>
#include <faiss/IndexHNSW.h>
#include <faiss/IndexIDMap.h>

#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <numeric>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#ifdef _OPENMP
#include <omp.h>
#endif

namespace graphene {

#ifdef GRAPHENEDB_HNSW_SWEEP
inline thread_local int benchmark_ef_search = 192;
#endif

class FaissVectorIndex final : public VectorIndex {
public:
  explicit FaissVectorIndex(uint32_t dim) : dim_(dim) {}

  Status add(uint32_t id, const std::vector<float>& vec) override {
    if (vec.size() != dim_) {
      return Status::error(ErrorCode::DimensionMismatch, "FaissVectorIndex dimension mismatch");
    }
    auto row = std::make_shared<const std::vector<float>>(vec);
    std::unique_lock lock(mu_);
    raw_[id] = row;
    update(id, row);
    return Status::ok();
  }

  Status remove(uint32_t id) override {
    std::unique_lock lock(mu_);
    if (raw_.erase(id)) update(id, nullptr);
    return Status::ok();
  }

  // The DB assigns distinct IDs before committing the batch. Validate all
  // inputs first so an invalid direct call cannot publish a partial batch.
  Status add_batch(const std::vector<Node>& nodes) {
    if (nodes.empty()) return Status::ok();
    std::unordered_set<uint32_t> ids;
    std::vector<std::pair<uint32_t, Row>> rows;
    rows.reserve(nodes.size());
    for (const auto& n : nodes) {
      if (n.vector.size() != dim_)
        return Status::error(ErrorCode::DimensionMismatch, "FaissVectorIndex dimension mismatch");
      if (!ids.insert(n.id).second)
        return Status::error(ErrorCode::InvalidInput, "duplicate vector ID");
      rows.emplace_back(n.id, std::make_shared<const std::vector<float>>(n.vector));
    }
    std::unique_lock lock(mu_);
    for (const auto& [id, row] : rows) {
      raw_[id] = row;
      record_change(id, row);
    }
    if (graph_) {
      try {
        apply_batch(*graph_, rows);
      } catch (const std::exception&) {
        graph_.reset();  // Rebuild from all committed rows on the next search.
        return Status::ok();
      }
      schedule_compaction();
    }
    return Status::ok();
  }

  std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const override {
    if (query.size() != dim_ || k == 0) return {};
    std::shared_lock lock(mu_);
    while (!graph_) {
      if (raw_.empty()) return {};
      lock.unlock();
      {
        std::unique_lock init(mu_);
        if (!graph_ && !raw_.empty()) graph_ = build(raw_);
      }
      lock.lock();
    }
    if (raw_.empty()) return {};

    auto q = unit(query);
    k = std::min(k, raw_.size());
    std::vector<float> distances(k, 0.0f);
    std::vector<faiss::idx_t> labels(k, -1);
    faiss::SearchParametersHNSW params;
    params.efSearch = kEfSearch;
#ifdef GRAPHENEDB_HNSW_SWEEP
    params.efSearch = benchmark_ef_search;
#endif
    if (!graph_->live.latest.empty()) params.sel = &graph_->live;
    graph_->index->search(1, q.data(), static_cast<faiss::idx_t>(k), distances.data(), labels.data(),
                          params.sel || params.efSearch != kEfSearch ? &params : nullptr);

    std::vector<SearchResult> out;
    out.reserve(k);
    for (size_t i = 0; i < k; ++i) {
      // Heavy deletion can exhaust the traversal before k live hits.
      if (labels[i] < 0 || !graph_->live.is_member(labels[i])) return exact(q, k);
      out.push_back({static_cast<uint32_t>(labels[i]), static_cast<double>(distances[i])});
    }
    return out;
  }

  const char* name() const override { return "faiss"; }

#ifdef GRAPHENEDB_HNSW_SWEEP
  size_t benchmark_graph_size() const {
    std::shared_lock lock(mu_);
    return graph_ ? static_cast<size_t>(graph_->index->ntotal) : 0;
  }
#endif

private:
  static constexpr int kHnswM = 32;
  static constexpr int kEfConstruction = 128;
  static constexpr int kEfSearch = 192;

  // FAISS can traverse retired vertices, but cannot return them. IDMap
  // translates the selector to external labels. Reusing a logical ID
  // must never make its old vector visible again.
  struct LiveLabels final : faiss::IDSelector {
    std::unordered_map<uint32_t, faiss::idx_t> latest;

    bool is_member(faiss::idx_t label) const override {
      auto it = latest.find(static_cast<uint32_t>(label));
      return it == latest.end() || it->second == label;
    }

    faiss::idx_t new_label(uint32_t id, faiss::idx_t slot) {
      auto it = latest.find(id);
      if (it == latest.end()) return id;
      // HNSW storage slots are signed 32-bit. The low 32 bits remain the ID.
      return it->second = (slot << 32) | id;
    }
  };
  struct Graph {
    std::unique_ptr<faiss::IndexIDMap2> index;
    LiveLabels live;
  };

  using Row = std::shared_ptr<const std::vector<float>>;
  using Rows = std::unordered_map<uint32_t, Row>;
  const uint32_t dim_;
  mutable std::shared_mutex mu_;
  Rows raw_;
  mutable std::unique_ptr<Graph> graph_;
  // One coalesced request per index, with a bounded last-write-per-ID log.
  static constexpr size_t kMaxPending = 4096;
  Rows pending_;
  bool requested_ = false, building_ = false, overflow_ = false;
  std::condition_variable_any wake_;
  std::jthread worker_;  // Destroy first: request stop and join before freeing state.

  std::vector<float> unit(const std::vector<float>& v) const {
    double norm = 0.0;
    for (float f : v) norm += static_cast<double>(f) * f;
    norm = std::sqrt(norm);
    if (norm < 1e-12) return v;
    std::vector<float> out(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
      out[i] = static_cast<float>(v[i] / norm);
    }
    return out;
  }

  std::vector<SearchResult> exact(const std::vector<float>& q, size_t k) const {
    std::vector<SearchResult> hits;
    hits.reserve(raw_.size());
    for (const auto& [id, vec] : raw_) {
      auto v = unit(*vec);
      hits.push_back({id, std::inner_product(v.begin(), v.end(), q.begin(), 0.0)});
    }
    std::partial_sort(hits.begin(), hits.begin() + k, hits.end(), [](const auto& a, const auto& b) {
      return a.score == b.score ? a.node_id < b.node_id : a.score > b.score;
    });
    hits.resize(k);
    return hits;
  }

  // Reserve before bulk construction so the next write need not copy the
  // entire flat store and neighbor table. Never change FAISS logical sizes.
  template<class Buffer>
  static void reserve_rows(Buffer& buffer, size_t rows, size_t stride) {
    if constexpr (requires { buffer.reserve(rows); buffer.max_size(); }) {
      if (stride && rows <= buffer.max_size() / stride) {
        try {
          buffer.reserve(rows * stride);
        } catch (const std::bad_alloc&) {
          // Optional headroom must not prevent a smaller build from fitting.
        }
      }
    }
  }

  static void reserve_graph(faiss::IndexHNSWFlat& base, faiss::IndexIDMap2& map, size_t count) {
    auto* storage = dynamic_cast<faiss::IndexFlatCodes*>(base.storage);
    if (!storage || !count) return;
    // At M=32 the expected degree capacity is about 65 slots per row.
    // Reserve an extra eighth, capped by a 32 MiB vector/link budget.
    constexpr size_t links = 2 * kHnswM + 2;
    const size_t row_bytes = storage->code_size + links * sizeof(faiss::HNSW::storage_idx_t);
    const size_t extra = std::min(count / 8, (size_t{32} << 20) / row_bytes);
    const size_t capacity = count + extra;
    reserve_rows(storage->codes, capacity, storage->code_size);
    reserve_rows(base.hnsw.neighbors, capacity, links);
    reserve_rows(base.hnsw.levels, capacity, 1);
    reserve_rows(base.hnsw.offsets, capacity + 1, 1);
    reserve_rows(map.id_map, capacity, 1);
    reserve_rows(map.rev_map, capacity, 1);
  }

  std::unique_ptr<Graph> build(const Rows& rows, std::stop_token stop = {}) const {
    auto base = std::make_unique<faiss::IndexHNSWFlat>(
      static_cast<int>(dim_), kHnswM, faiss::METRIC_INNER_PRODUCT);
    base->hnsw.efConstruction = kEfConstruction;
    base->hnsw.efSearch = kEfSearch;

    auto idmap = std::make_unique<faiss::IndexIDMap2>(base.get());
    reserve_graph(*base, *idmap, rows.size());
    idmap->own_fields = true;
    base.release();  // Transfer only after the wrapper constructed successfully.
    // Preserve the original single bulk build on first use. Background work
    // uses smaller batches so close can cancel between FAISS calls.
    const size_t batch = stop.stop_possible() ? 256 : rows.size();
    std::vector<float> vectors;
    std::vector<faiss::idx_t> ids;
    vectors.reserve(batch * dim_);
    ids.reserve(batch);
    for (const auto& [id, row] : rows) {
      auto normalized = unit(*row);
      vectors.insert(vectors.end(), normalized.begin(), normalized.end());
      ids.push_back(id);
      if (ids.size() == batch) {
        if (stop.stop_requested()) return {};
        idmap->add_with_ids(ids.size(), vectors.data(), ids.data());
        vectors.clear();
        ids.clear();
      }
    }
    if (!ids.empty())
      idmap->add_with_ids(static_cast<faiss::idx_t>(ids.size()), vectors.data(), ids.data());
    auto result = std::make_unique<Graph>();
    result->index = std::move(idmap);
    return result;
  }

  void apply(Graph& graph, uint32_t id, const Row& row) const {
    if (graph.index->rev_map.count(id)) graph.live.latest[id] = -1;
    if (!row) return;
    auto v = unit(*row);
    const auto label = graph.live.new_label(id, graph.index->ntotal);
    graph.index->add_with_ids(1, v.data(), &label);
  }

  template<class Changes>
  void apply_batch(Graph& graph, const Changes& changes) const {
    std::vector<float> vectors;
    std::vector<faiss::idx_t> labels;
    vectors.reserve(changes.size() * dim_);
    labels.reserve(changes.size());
    for (const auto& [id, row] : changes) {
      if (graph.index->rev_map.count(id)) graph.live.latest[id] = -1;
      if (!row) continue;
      auto v = unit(*row);
      vectors.insert(vectors.end(), v.begin(), v.end());
      labels.push_back(graph.live.new_label(id, graph.index->ntotal + labels.size()));
    }
    if (!labels.empty())
      graph.index->add_with_ids(labels.size(), vectors.data(), labels.data());
  }

  bool needs_compaction() const {
    return graph_ && static_cast<size_t>(graph_->index->ntotal) - raw_.size() >=
                         std::max<size_t>(256, raw_.size() / 8);
  }

  void record_change(uint32_t id, const Row& row) {
    // Never publish a snapshot missing a committed change.
    if (building_ && !overflow_) {
      try {
        if (pending_.size() >= kMaxPending && !pending_.count(id)) overflow_ = true;
        else pending_[id] = row;
      } catch (const std::exception&) {
        overflow_ = true;
      }
    }
  }

  void update(uint32_t id, const Row& row) {
    record_change(id, row);
    if (!graph_) return;  // Initial ingest and WAL replay stay lazy.
    try {
      apply(*graph_, id, row);
    } catch (const std::exception&) {
      graph_.reset();  // Discard a partially updated graph, retain committed rows.
      return;
    }
    schedule_compaction();
  }

  void schedule_compaction() {
    if (!building_ && !requested_ && needs_compaction()) {
      if (!worker_.joinable()) {
        try {
          worker_ = std::jthread([this](std::stop_token stop) { compact(stop); });
        } catch (const std::system_error&) {
          return;  // Keep serving the live graph and retry on a later write.
        }
      }
      requested_ = true;
      wake_.notify_one();
    }
  }

  void compact(std::stop_token stop) {
#ifdef _OPENMP
    omp_set_num_threads(1);
#endif
    std::unique_lock lock(mu_);
    while (wake_.wait(lock, stop, [this] { return requested_; })) {
      if (stop.stop_requested()) return;
      requested_ = false;
      if (!needs_compaction()) continue;
      building_ = true;
      overflow_ = false;
      try {
        Rows snapshot = raw_;  // Immutable vector payloads are shared.
        lock.unlock();
        auto next = build(snapshot, stop);
        snapshot.clear();
        lock.lock();
        while (!stop.stop_requested() && !overflow_ && !pending_.empty()) {
          Rows changes;
          changes.swap(pending_);
          lock.unlock();
          for (const auto& [id, row] : changes) {
            if (stop.stop_requested()) return;
            apply(*next, id, row);
          }
          lock.lock();
        }
        if (stop.stop_requested()) return;
        if (!overflow_) graph_.swap(next);
        building_ = false;
        pending_.clear();
        requested_ = needs_compaction();
        lock.unlock();
        next.reset();  // Release the previous graph outside the publication lock.
        lock.lock();
      } catch (const std::exception&) {
        if (!lock.owns_lock()) lock.lock();
        building_ = false;
        pending_.clear();  // Live graph is unaffected. Retry on the next mutation.
      }
    }
  }
};

}  // namespace graphene

#endif
