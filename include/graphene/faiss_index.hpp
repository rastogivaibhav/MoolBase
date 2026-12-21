#pragma once

#include "graphene/vector_index.hpp"

#ifdef GRAPHENEDB_HAS_FAISS

#include <faiss/IndexFlatCodes.h>
#include <faiss/IndexHNSW.h>
#include <faiss/IndexIDMap.h>

#include <chrono>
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
struct SearchTrace {
  using Clock = std::chrono::steady_clock;
  Clock::time_point start, acquired, scanned, merged;
  size_t buffered = 0;
};
inline thread_local SearchTrace benchmark_trace;
inline thread_local std::chrono::nanoseconds benchmark_wait{};
#endif

class FaissVectorIndex final : public VectorIndex {
public:
  explicit FaissVectorIndex(uint32_t dim) : dim_(dim) {}

  Status add(uint32_t id, const std::vector<float>& vec) override {
    if (vec.size() != dim_)
      return Status::error(ErrorCode::DimensionMismatch, "FaissVectorIndex dimension mismatch");
    auto row = std::make_shared<const std::vector<float>>(vec);
    std::unique_lock lock(mu_);
    wait_for_room(lock, 1);
    raw_[id] = row;
    if (!graphs_.empty()) {
      try {
        retire(id);
        buffer_[id] = unit(vec);
        schedule();
      } catch (const std::exception&) {
        invalidate();
      }
    }
    return Status::ok();
  }

  Status remove(uint32_t id) override {
    std::unique_lock lock(mu_);
    if (raw_.erase(id) && !graphs_.empty()) {
      try {
        retire(id);
        schedule();
      } catch (const std::exception&) {
        invalidate();
      }
    }
    return Status::ok();
  }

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
    wait_for_room(lock, rows.size());
    for (const auto& [id, row] : rows) raw_[id] = row;
    if (graphs_.empty()) return Status::ok();  // Bulk load and replay remain lazy.
    try {
      for (const auto& [id, row] : rows) retire(id);
      if (rows.size() > kMaxBuffered) {
        // A single oversized commit must not be split across visibility boundaries.
        graphs_.push_back(build(Rows(rows.begin(), rows.end())));
      } else {
        for (const auto& [id, row] : rows) buffer_[id] = unit(*row);
      }
      schedule();
    } catch (const std::exception&) {
      invalidate();
    }
    return Status::ok();
  }

  std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const override {
    if (query.size() != dim_ || k == 0) return {};
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_trace = {};
    benchmark_trace.start = SearchTrace::Clock::now();
#endif
    std::shared_lock lock(mu_);
    while (graphs_.empty()) {
      if (raw_.empty()) return {};
      lock.unlock();
      {
        std::unique_lock init(mu_);
        if (graphs_.empty() && !raw_.empty()) graphs_.push_back(build(raw_));
      }
      lock.lock();
    }
    if (raw_.empty()) return {};
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_trace.acquired = SearchTrace::Clock::now();
    benchmark_trace.buffered = buffer_.size();
#endif
    auto q = unit(query);
    k = std::min(k, raw_.size());
    std::vector<SearchResult> out;
    std::vector<float> distances(k);
    std::vector<faiss::idx_t> labels(k);
    for (const auto& graph : graphs_) {
      const size_t take = std::min(k, graph->live_size());
      if (!take) continue;
      faiss::SearchParametersHNSW params;
      params.efSearch = kEfSearch;
#ifdef GRAPHENEDB_HNSW_SWEEP
      params.efSearch = benchmark_ef_search;
#endif
      if (!graph->retired.empty()) params.sel = graph.get();
      graph->index->search(1, q.data(), static_cast<faiss::idx_t>(take), distances.data(), labels.data(),
                           params.sel || params.efSearch != kEfSearch ? &params : nullptr);
      for (size_t i = 0; i < take; ++i) {
        if (labels[i] < 0 || !graph->is_member(labels[i])) return exact(q, k);
        out.push_back({static_cast<uint32_t>(labels[i]), static_cast<double>(distances[i])});
      }
    }
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_trace.scanned = SearchTrace::Clock::now();
#endif
    for (const auto& [id, v] : buffer_)
      out.push_back({id, std::inner_product(v.begin(), v.end(), q.begin(), 0.0)});
    if (out.size() < k) return exact(q, k);
    if (graphs_.size() > 1 || !buffer_.empty()) {
      std::partial_sort(out.begin(), out.begin() + k, out.end(), better);
      out.resize(k);
    }
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_trace.merged = SearchTrace::Clock::now();
#endif
    return out;
  }

  const char* name() const override { return "faiss"; }

#ifdef GRAPHENEDB_HNSW_SWEEP
  size_t benchmark_graph_size() const {
    std::shared_lock lock(mu_);
    size_t slots = 0;
    for (const auto& g : graphs_) slots += g->index->ntotal;
    return slots;
  }

  size_t benchmark_buffered() const {
    std::shared_lock lock(mu_);
    return buffer_.size();
  }
#endif

private:
  static constexpr int kHnswM = 32;
  static constexpr int kEfConstruction = 128;
  static constexpr int kEfSearch = 192;
  static constexpr size_t kMaxBuffered = 4096;
  static constexpr size_t kMaxGraphs = 8;

  // An ID occurs at most once within each immutable graph. Only its latest
  // generation is visible across the graphs and the exact buffer.
  struct Graph final : faiss::IDSelector {
    std::unique_ptr<faiss::IndexIDMap2> index;
    std::unordered_set<uint32_t> retired;

    bool is_member(faiss::idx_t id) const override {
      return !retired.count(static_cast<uint32_t>(id));
    }
    size_t live_size() const { return index->id_map.size() - retired.size(); }
    void retire(uint32_t id) {
      if (index->rev_map.count(id)) retired.insert(id);
    }
  };

  using Row = std::shared_ptr<const std::vector<float>>;
  using Rows = std::unordered_map<uint32_t, Row>;
  const uint32_t dim_;
  mutable std::shared_mutex mu_;
  Rows raw_;
  mutable std::vector<std::unique_ptr<Graph>> graphs_;
  std::unordered_map<uint32_t, std::vector<float>> buffer_;
  std::unordered_set<uint32_t> changed_;
  bool requested_ = false, building_ = false, overflow_ = false;
  std::condition_variable_any wake_, drained_;
  std::jthread worker_;  // Destroy first so cancellation and join precede state teardown.

  static bool better(const SearchResult& a, const SearchResult& b) {
    return a.score == b.score ? a.node_id < b.node_id : a.score > b.score;
  }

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

  bool too_many_retired() const {
    size_t retired = 0;
    for (const auto& g : graphs_) retired += g->retired.size();
    return retired >= std::max<size_t>(256, raw_.size() / 8);
  }

  bool needs_compaction() const {
    return graphs_.size() >= kMaxGraphs || too_many_retired();
  }

  void wait_for_room(std::unique_lock<std::shared_mutex>& lock, size_t count) {
    // Wait before publishing any part of the batch. The worker never needs
    // the database lock and the condition wait releases the index lock.
#ifdef GRAPHENEDB_HNSW_SWEEP
    auto start = SearchTrace::Clock::now();
#endif
    drained_.wait(lock, [&] {
      if (graphs_.empty()) return true;
      if (count > kMaxBuffered) return !building_ && graphs_.size() < kMaxGraphs;
      return buffer_.size() <= kMaxBuffered - count;
    });
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_wait = std::chrono::duration_cast<std::chrono::nanoseconds>(SearchTrace::Clock::now() - start);
#endif
  }

  void retire(uint32_t id) {
    for (auto& g : graphs_) g->retire(id);
    buffer_.erase(id);
    if (building_ && !overflow_) {
      if (changed_.size() >= kMaxBuffered && !changed_.count(id)) overflow_ = true;
      else changed_.insert(id);
    }
  }

  void invalidate() {
    // Derived state only. A failed allocation or worker startup cannot
    // discard committed rows or let an old candidate supersede them.
    if (building_) overflow_ = true;
    graphs_.clear();
    buffer_.clear();
    requested_ = false;
    drained_.notify_all();
  }

  void schedule() {
    if (building_ || (buffer_.empty() && !needs_compaction())) return;
    if (!worker_.joinable())
      worker_ = std::jthread([this](std::stop_token stop) { integrate(stop); });
    requested_ = true;
    wake_.notify_one();
  }

  // Maintain size tiers: merge the newest smaller graphs into this flush.
  // At the tier limit merge at least two, even without buffered writes.
  size_t capture(Rows& snapshot) const {
    if (too_many_retired()) {
      snapshot = raw_;
      return 0;
    }
    for (const auto& [id, v] : buffer_) snapshot.emplace(id, raw_.at(id));
    size_t keep = graphs_.size();
    while (keep && ((graphs_.size() >= kMaxGraphs && keep > kMaxGraphs - 2) ||
                    graphs_[keep - 1]->live_size() <= snapshot.size())) {
      const auto& g = graphs_[--keep];
      for (auto label : g->index->id_map) {
        auto id = static_cast<uint32_t>(label);
        if (g->is_member(id)) snapshot.emplace(id, raw_.at(id));
      }
    }
    return keep;
  }

  void integrate(std::stop_token stop) {
#ifdef _OPENMP
    omp_set_num_threads(1);
#endif
    std::unique_lock lock(mu_);
    while (wake_.wait(lock, stop, [this] { return requested_; })) {
      if (stop.stop_requested()) return;
      // Coalesce bursts without delaying commit or search visibility.
      wake_.wait_for(lock, stop, std::chrono::milliseconds(5), [this] {
        return buffer_.size() >= 256 || needs_compaction();
      });
      if (stop.stop_requested()) return;
      requested_ = false;
      if (buffer_.empty() && !needs_compaction()) continue;
      try {
        Rows snapshot;
        const size_t keep = capture(snapshot);
        building_ = true;
        overflow_ = false;
        changed_.clear();
        lock.unlock();
        auto next = build(snapshot, stop);
        lock.lock();
        if (stop.stop_requested()) return;
        building_ = false;
        if (!overflow_) {
          // Writes racing the build stay in the exact buffer. Suppress
          // their snapshot versions and publish all tiers in one lock.
          for (auto id : changed_) next->retire(id);
          for (auto it = buffer_.begin(); it != buffer_.end();) {
            if (!changed_.count(it->first)) it = buffer_.erase(it);
            else ++it;
          }
          graphs_.resize(keep);
          graphs_.push_back(std::move(next));
        }
        requested_ = !buffer_.empty() || needs_compaction();
        drained_.notify_all();
        lock.unlock();
        snapshot.clear();
        next.reset();
        lock.lock();
      } catch (const std::exception&) {
        if (!lock.owns_lock()) lock.lock();
        building_ = false;
        invalidate();
      }
    }
  }
};

}  // namespace graphene

#endif
