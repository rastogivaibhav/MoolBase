#pragma once

#include "graphene/vector_index.hpp"

#ifdef GRAPHENEDB_HAS_FAISS

#include <faiss/IndexFlat.h>
#include <faiss/IndexFlatCodes.h>
#include <faiss/IndexHNSW.h>
#include <faiss/impl/io.h>
#include <faiss/index_io.h>
#include <faiss/clone_index.h>
#include <functional>
#include <stdexcept>
#include <faiss/IndexIDMap.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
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
struct GraphProbe {
  int threads;
  bool filter;
  std::chrono::nanoseconds elapsed{};
};
inline thread_local GraphProbe* benchmark_probe = nullptr;
inline thread_local std::chrono::nanoseconds benchmark_wait{};
#endif

struct FaissIndexOptions {
  int m{32};
  int ef_construction{128};
  int ef_search{512};
  // Below this many rows no graph is built and search scans exactly.
  size_t exact_threshold{0};
};

class FaissVectorIndex final : public VectorIndex {
public:
  explicit FaissVectorIndex(uint32_t dim, FaissIndexOptions options = {})
      : dim_(dim), opt_(options) {}

  ~FaissVectorIndex() override {
    std::unique_lock lock(mu_);
    closing_ = true;
    worker_.request_stop();
    compactor_.request_stop();
  }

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
        writable_block().append(id, unit(vec));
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
        for (const auto& [id, row] : rows) writable_block().append(id, unit(*row));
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
    if (graphs_.empty() && !raw_.empty() && raw_.size() < opt_.exact_threshold)
      return exact(unit(query), std::min(k, raw_.size()));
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
    benchmark_trace.buffered = pending_rows();
#endif
    auto q = unit(query);
    k = std::min(k, raw_.size());
    std::vector<SearchResult> out;
    out.reserve(k);
    std::vector<float> distances(k);
    std::vector<faiss::idx_t> labels(k);
    const size_t graph_count = graphs_.size() + (prefix_ ? 1 : 0);
    // A single graph already returns ordered results. For multiple sources,
    // keep the worst retained hit at the heap root throughout the scan.
    const bool merge = graph_count > 1 || !pending_.empty();
    for (size_t i_graph = 0; i_graph < graph_count; ++i_graph) {
      const auto& graph = i_graph == graphs_.size() ? prefix_ : graphs_[i_graph];
      const size_t take = std::min(k, graph->live_size());
      if (!take) continue;
      faiss::SearchParametersHNSW params;
      params.efSearch = opt_.ef_search;
#ifdef GRAPHENEDB_HNSW_SWEEP
      params.efSearch = benchmark_ef_search;
#endif
      auto traverse = [&](bool filter) {
        // A one-query HNSW traversal is serial. Avoid the IDMap OpenMP
        // translation pass and translate only the returned slots below.
        params.sel = filter && graph->retired ? graph.get() : nullptr;
        graph->index->index->search(1, q.data(), static_cast<faiss::idx_t>(take), distances.data(),
                                    labels.data(), params.sel || params.efSearch != opt_.ef_search ? &params : nullptr);
      };
#ifdef GRAPHENEDB_HNSW_SWEEP
      // Time a discarded traversal on the same retired graph. Always
      // overwrite its output with a fully filtered search before use.
      if (benchmark_probe && graph->retired) {
        const int saved = omp_get_max_threads();
        omp_set_num_threads(benchmark_probe->threads);
        auto start = SearchTrace::Clock::now();
        traverse(benchmark_probe->filter);
        benchmark_probe->elapsed += std::chrono::duration_cast<std::chrono::nanoseconds>(
            SearchTrace::Clock::now() - start);
        omp_set_num_threads(saved);
      }
#endif
      traverse(true);
      for (size_t i = 0; i < take; ++i) {
        if (!graph->is_member(labels[i])) return exact(q, k);
        auto id = graph->index->id_map[static_cast<size_t>(labels[i])];
        SearchResult hit{static_cast<uint32_t>(id), static_cast<double>(distances[i])};
        if (merge) retain(out, k, hit);
        else out.push_back(hit);
      }
    }
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_trace.scanned = SearchTrace::Clock::now();
#endif
    for (const auto& segment : pending_) segment.scan(q, k, out);
    if (out.size() < k) return exact(q, k);
    if (merge) std::sort_heap(out.begin(), out.end(), better);
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_trace.merged = SearchTrace::Clock::now();
#endif
    return out;
  }

  // Best k rows that pass the predicate. Selective filters are answered by an
  // exact scan of the matching rows; broad ones filter during graph traversal.
  std::vector<SearchResult> search_filtered(
      const std::vector<float>& query, size_t k,
      const std::function<bool(uint32_t)>& allowed) const override {
    if (query.size() != dim_ || k == 0) return {};
    std::shared_lock lock(mu_);
    std::unordered_set<uint32_t> ids;
    for (;;) {
      ids.clear();
      for (const auto& entry : raw_)
        if (allowed(entry.first)) ids.insert(entry.first);
      if (ids.empty()) return {};
      if (ids.size() <= std::max(opt_.exact_threshold, raw_.size() / 16))
        return exact(unit(query), std::min(k, ids.size()), &ids);
      if (!graphs_.empty()) break;
      lock.unlock();
      {
        std::unique_lock init(mu_);
        if (graphs_.empty() && !raw_.empty()) graphs_.push_back(build(raw_));
      }
      lock.lock();
    }
    const auto q = unit(query);
    k = std::min(k, ids.size());
    std::vector<SearchResult> out;
    out.reserve(k);
    std::vector<float> distances(k);
    std::vector<faiss::idx_t> labels(k);
    const size_t graph_count = graphs_.size() + (prefix_ ? 1 : 0);
    for (size_t i_graph = 0; i_graph < graph_count; ++i_graph) {
      const auto& graph = i_graph == graphs_.size() ? prefix_ : graphs_[i_graph];
      const size_t take = std::min(k, graph->live_size());
      if (!take) continue;
      Matching selector(*graph, ids);
      faiss::SearchParametersHNSW params;
      params.efSearch = opt_.ef_search;
      params.sel = &selector;
      graph->index->index->search(1, q.data(), static_cast<faiss::idx_t>(take), distances.data(),
                                  labels.data(), &params);
      for (size_t i = 0; i < take; ++i) {
        if (!selector.is_member(labels[i])) continue;
        auto id = graph->index->id_map[static_cast<size_t>(labels[i])];
        retain(out, k, {static_cast<uint32_t>(id), static_cast<double>(distances[i])});
      }
    }
    for (const auto& segment : pending_) segment.scan(q, k, out, &ids);
    if (out.size() < k) return exact(q, k, &ids);
    std::sort_heap(out.begin(), out.end(), better);
    return out;
  }

  // The row exactly as added. Valid until that ID is replaced or removed, so
  // the caller must serialize this view against writers.
  std::span<const float> stored_vector(uint32_t id) const { return *raw_.at(id); }

  // Derived cache of the built graphs, or empty when none exist. Retired
  // vectors are zeroed so a saved cache never carries deleted values.
  std::string serialize() const {
    std::shared_lock lock(mu_);
    std::vector<const Graph*> saved;
    for (const auto& g : graphs_)
      if (g->live_size()) saved.push_back(g.get());
    if (prefix_ && prefix_->live_size()) saved.push_back(prefix_.get());
    if (saved.empty()) return {};
    std::string out(kCacheMagic, sizeof(kCacheMagic));
    put(out, dim_);
    put(out, static_cast<uint32_t>(opt_.m));
    put(out, static_cast<uint32_t>(opt_.ef_construction));
    put(out, static_cast<uint32_t>(saved.size()));
    for (const Graph* g : saved) {
      const size_t slots = g->index->id_map.size();
      put(out, static_cast<uint64_t>(slots));
      for (size_t slot = 0; slot < slots; ++slot) {
        const auto id = static_cast<uint32_t>(g->index->id_map[slot]);
        put(out, g->is_member(static_cast<faiss::idx_t>(slot)) ? row_hash(*raw_.at(id)) : uint64_t{0});
      }
      const faiss::Index* source = g->index.get();
      std::unique_ptr<faiss::Index> clean;
      if (g->retired) {
        clean.reset(faiss::clone_index(source));
        auto* map = dynamic_cast<faiss::IndexIDMap2*>(clean.get());
        auto* hnsw = map ? dynamic_cast<faiss::IndexHNSW*>(map->index) : nullptr;
        auto* flat = hnsw ? dynamic_cast<faiss::IndexFlatCodes*>(hnsw->storage) : nullptr;
        if (!flat) throw std::runtime_error("FAISS graph clone failed");
        for (size_t slot = 0; slot < slots; ++slot)
          if (!g->is_member(static_cast<faiss::idx_t>(slot)))
            std::memset(flat->codes.data() + slot * flat->code_size, 0, flat->code_size);
        source = clean.get();
      }
      faiss::VectorIOWriter writer;
      faiss::write_index(source, &writer);
      put(out, static_cast<uint64_t>(writer.data.size()));
      out.append(reinterpret_cast<const char*>(writer.data.data()), writer.data.size());
    }
    put(out, fnv(out.data(), out.size()));
    return out;
  }

  // Adopt a cache after the rows were loaded and before the first search.
  // Each saved slot is kept only if its row still has the same value; other
  // rows are indexed as new writes. Returns false if the cache is unusable.
  bool restore(const std::string& bytes) {
    std::unique_lock lock(mu_);
    if (!graphs_.empty() || raw_.empty()) return false;
    if (bytes.size() < sizeof(kCacheMagic) + sizeof(uint64_t) ||
        std::memcmp(bytes.data(), kCacheMagic, sizeof(kCacheMagic)) != 0)
      return false;
    const size_t end = bytes.size() - sizeof(uint64_t);
    size_t at = end;
    uint64_t checksum = 0;
    if (!get(bytes, at, bytes.size(), checksum) || checksum != fnv(bytes.data(), end)) return false;
    at = sizeof(kCacheMagic);
    uint32_t dim = 0, m = 0, ef_construction = 0, count = 0;
    if (!get(bytes, at, end, dim) || !get(bytes, at, end, m) ||
        !get(bytes, at, end, ef_construction) || !get(bytes, at, end, count))
      return false;
    if (dim != dim_ || m != static_cast<uint32_t>(opt_.m) ||
        ef_construction != static_cast<uint32_t>(opt_.ef_construction) || count > kMaxGraphs)
      return false;
    try {
      std::vector<std::unique_ptr<Graph>> loaded;
      std::unordered_set<uint32_t> covered;
      for (uint32_t i = 0; i < count; ++i) {
        uint64_t slots = 0, size = 0;
        if (!get(bytes, at, end, slots) || slots > (end - at) / sizeof(uint64_t)) return false;
        std::vector<uint64_t> hashes(slots);
        for (auto& hash : hashes)
          if (!get(bytes, at, end, hash)) return false;
        if (!get(bytes, at, end, size) || size > end - at) return false;
        faiss::VectorIOReader reader;
        reader.data.assign(bytes.begin() + at, bytes.begin() + at + size);
        at += size;
        std::unique_ptr<faiss::Index> index(faiss::read_index(&reader));
        auto* map = dynamic_cast<faiss::IndexIDMap2*>(index.get());
        auto* hnsw = map ? dynamic_cast<faiss::IndexHNSW*>(map->index) : nullptr;
        if (!hnsw || map->id_map.size() != slots || map->d != static_cast<int>(dim_) ||
            map->ntotal != static_cast<faiss::idx_t>(slots) || !well_formed(*hnsw, slots))
          return false;
        hnsw->hnsw.efSearch = opt_.ef_search;
        auto graph = std::make_unique<Graph>();
        index.release();
        graph->index.reset(map);
        graph->mask.resize((slots + 63) / 64);
        for (size_t slot = 0; slot < slots; ++slot) {
          const auto id = static_cast<uint32_t>(map->id_map[slot]);
          const auto row = raw_.find(id);
          if (hashes[slot] && row != raw_.end() && row_hash(*row->second) == hashes[slot] &&
              covered.insert(id).second)
            continue;
          graph->mask[slot / 64] |= uint64_t{1} << (slot % 64);
          ++graph->retired;
        }
        if (graph->live_size()) loaded.push_back(std::move(graph));
      }
      if (loaded.empty()) return false;
      Rows missing;
      for (const auto& [id, row] : raw_)
        if (!covered.count(id)) missing.emplace(id, row);
      graphs_ = std::move(loaded);
      if (missing.size() > kMaxBuffered) {
        graphs_.push_back(build(missing));
      } else {
        for (const auto& [id, row] : missing) writable_block().append(id, unit(*row));
      }
      schedule();
      return true;
    } catch (const std::exception&) {
      invalidate();
      return false;
    }
  }

  const char* name() const override { return "faiss"; }

#ifdef GRAPHENEDB_HNSW_SWEEP
  size_t benchmark_graph_size() const {
    std::shared_lock lock(mu_);
    size_t slots = prefix_ ? prefix_->index->id_map.size() : 0;
    for (const auto& g : graphs_) slots += g->index->ntotal;
    return slots;
  }

  size_t benchmark_buffered() const {
    std::shared_lock lock(mu_);
    return pending_rows();
  }
#endif

private:
  static constexpr char kCacheMagic[8] = {'M', 'B', 'H', 'N', 'S', 'W', '0', '1'};
  static constexpr size_t kMaxBuffered = 4096;
  static constexpr size_t kMaxGraphs = 8;

  // An ID occurs at most once within each immutable graph. Only its latest
  // generation is visible across the graphs and the exact buffer.
  struct Graph final : faiss::IDSelector {
    std::unique_ptr<faiss::IndexIDMap2> index;
    // Select on local HNSW slots, never on user IDs. Allocate outside
    // the publication lock during graph construction.
    std::vector<uint64_t> mask;
    size_t retired = 0;

    bool is_member(faiss::idx_t slot) const override {
      if (slot < 0 || static_cast<size_t>(slot) >= index->id_map.size()) return false;
      return !(mask[slot / 64] & (uint64_t{1} << (slot % 64)));
    }
    size_t live_size() const { return index->id_map.size() - retired; }
    void retire(uint32_t id) {
      auto it = index->rev_map.find(id);
      if (it == index->rev_map.end() || !is_member(it->second)) return;
      const auto slot = it->second;
      mask[slot / 64] |= uint64_t{1} << (slot % 64);
      ++retired;
    }
  };

  // Live slots of one graph that also match the caller's filter.
  struct Matching final : faiss::IDSelector {
    Matching(const Graph& g, const std::unordered_set<uint32_t>& i) : graph(g), ids(i) {}
    bool is_member(faiss::idx_t slot) const override {
      return graph.is_member(slot) &&
             ids.count(static_cast<uint32_t>(graph.index->id_map[static_cast<size_t>(slot)]));
    }
    const Graph& graph;
    const std::unordered_set<uint32_t>& ids;
  };

  using Row = std::shared_ptr<const std::vector<float>>;
  using Rows = std::unordered_map<uint32_t, Row>;
  const uint32_t dim_;
  const FaissIndexOptions opt_;
  mutable std::shared_mutex mu_;
  Rows raw_;
  mutable std::vector<std::unique_ptr<Graph>> graphs_;
  // Only the flush worker publishes prefixes. Keep the partial graph
  // out of compaction until the worker publishes its final version.
  std::unique_ptr<Graph> prefix_;
  struct Block {
    std::vector<float> values;
    std::vector<uint32_t> ids;
    std::unordered_map<uint32_t, size_t> positions;

    size_t size() const { return ids.size(); }
    bool empty() const { return ids.empty(); }
    void clear() {
      values.clear();
      ids.clear();
      positions.clear();
    }

    // retire() removes the previous version before every append.
    void append(uint32_t id, const std::vector<float>& unit_row) {
      positions.emplace(id, size());
      ids.push_back(id);
      values.insert(values.end(), unit_row.begin(), unit_row.end());
    }

    void erase(uint32_t id) {
      auto it = positions.find(id);
      if (it == positions.end()) return;
      const size_t width = values.size() / size();
      const size_t slot = it->second;
      if (slot != size() - 1) {
        std::copy_n(values.end() - width, width, values.begin() + slot * width);
        ids[slot] = ids.back();
        positions.at(ids[slot]) = slot;
      }
      positions.erase(it);
      ids.pop_back();
      values.resize(values.size() - width);
    }

    void scan(const std::vector<float>& q, size_t k, std::vector<SearchResult>& out,
              const std::unordered_set<uint32_t>* only = nullptr) const {
      for (size_t i = 0; i < size(); ++i) {
        if (only && !only->count(ids[i])) continue;
        double score = 0;
        const size_t offset = i * q.size();
#ifdef _OPENMP
#pragma omp simd reduction(+:score)
#endif
        for (size_t j = 0; j < q.size(); ++j)
          score += values[offset + j] * q[j];
        retain(out, k, {ids[i], score});
      }
    }
  };

  // A burst may seal up to four additional flat segments. Bound their
  // logical vector payload to 32 MiB, even for high-dimensional indexes.
  std::vector<Block> pending_;

  size_t segment_limit() const {
    const size_t rows = (size_t{32} << 20) / sizeof(float) / std::max<size_t>(1, dim_);
    return std::min<size_t>(4, rows / kMaxBuffered);
  }

  size_t pending_rows() const {
    size_t n = 0;
    for (const auto& segment : pending_) n += segment.size();
    return n;
  }

  size_t capacity() const { return (2 + segment_limit()) * kMaxBuffered; }

  Block& writable_block() {
    for (auto it = pending_.rbegin(); it != pending_.rend(); ++it)
      if (it->size() < kMaxBuffered) return *it;
    return pending_.emplace_back();
  }

  bool can_flush() const { return !pending_.empty(); }

  void erase_pending(uint32_t id) {
    for (auto& segment : pending_) segment.erase(id);
  }

  // Smoothed wall time per flushed row. Include contention between slices,
  // but exclude idle time between flushes.
  using Clock = std::chrono::steady_clock;
  double row_us_ = 0;

  void record_progress(Clock::time_point& since, size_t rows) {
    const auto now = Clock::now();
    const double sample = std::chrono::duration<double, std::micro>(now - since).count() / rows;
    row_us_ = row_us_ ? 0.75 * row_us_ + 0.25 * sample : sample;
    since = now;
  }

  size_t generation_ = 0;
  bool building_ = false, closing_ = false;
  // Shared by the two background workers only. Never wait for this
  // permit under mu_ or hold it while publishing a graph.
  mutable std::mutex build_permit_;
  mutable std::condition_variable_any wake_;
  std::condition_variable_any drained_;
  std::jthread worker_, compactor_;  // Join before shared state is destroyed.

  static bool better(const SearchResult& a, const SearchResult& b) {
    return a.score == b.score ? a.node_id < b.node_id : a.score > b.score;
  }

  static void retain(std::vector<SearchResult>& out, size_t k, SearchResult hit) {
    if (out.size() < k) {
      out.push_back(hit);
    } else {
      if (!better(hit, out.front())) return;
      std::pop_heap(out.begin(), out.end(), better);
      out.back() = hit;
    }
    std::push_heap(out.begin(), out.end(), better);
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

  // Cosine over the stored rows without copying them.
  std::vector<SearchResult> exact(const std::vector<float>& q, size_t k,
                                  const std::unordered_set<uint32_t>* only = nullptr) const {
    std::vector<SearchResult> hits;
    hits.reserve(std::min(k, raw_.size()));
    for (const auto& [id, row] : raw_) {
      if (only && !only->count(id)) continue;
      double dot = 0, norm = 0;
      for (size_t i = 0; i < q.size(); ++i) {
        const double v = (*row)[i];
        dot += v * q[i];
        norm += v * v;
      }
      norm = std::sqrt(norm);
      retain(hits, k, {id, norm < 1e-12 ? dot : dot / norm});
    }
    std::sort_heap(hits.begin(), hits.end(), better);
    return hits;
  }

  // Traversal trusts these arrays, so a cache with any index out of range is
  // rejected. The checksum only catches accidental damage.
  bool well_formed(const faiss::IndexHNSW& index, size_t slots) const {
    const auto* flat = dynamic_cast<const faiss::IndexFlat*>(index.storage);
    const auto total = static_cast<faiss::idx_t>(slots);
    const int dim = static_cast<int>(dim_);
    if (!slots || !flat || index.d != dim || flat->d != dim || index.ntotal != total ||
        flat->ntotal != total || index.metric_type != faiss::METRIC_INNER_PRODUCT ||
        flat->metric_type != faiss::METRIC_INNER_PRODUCT ||
        flat->code_size != dim_ * sizeof(float) || flat->codes.size() != slots * flat->code_size)
      return false;
    const auto& graph = index.hnsw;
    const faiss::IndexHNSWFlat expected(dim, opt_.m, faiss::METRIC_INNER_PRODUCT);
    const auto& cumulative = graph.cum_nneighbor_per_level;
    if (cumulative != expected.hnsw.cum_nneighbor_per_level || graph.levels.size() != slots ||
        graph.offsets.size() != slots + 1 || graph.offsets[0] != 0)
      return false;
    for (size_t i = 0; i < slots; ++i) {
      const int levels = graph.levels[i];
      if (levels < 1 || levels >= static_cast<int>(cumulative.size()) || levels > graph.max_level + 1 ||
          graph.offsets[i + 1] != graph.offsets[i] + static_cast<size_t>(cumulative[levels]))
        return false;
    }
    if (graph.neighbors.size() != graph.offsets[slots] || graph.entry_point < 0 ||
        static_cast<size_t>(graph.entry_point) >= slots ||
        graph.levels[graph.entry_point] != graph.max_level + 1)
      return false;
    for (size_t i = 0; i < slots; ++i)
      for (int level = 0; level < graph.levels[i]; ++level)
        for (size_t j = graph.offsets[i] + cumulative[level]; j < graph.offsets[i] + cumulative[level + 1]; ++j) {
          const auto next = graph.neighbors[j];
          if (next >= 0 && (static_cast<size_t>(next) >= slots || graph.levels[next] <= level))
            return false;
        }
    return true;
  }

  template <class T>
  static void put(std::string& out, const T& value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(T));
  }
  template <class T>
  static bool get(const std::string& in, size_t& at, size_t end, T& value) {
    if (at > end || end - at < sizeof(T)) return false;
    std::memcpy(&value, in.data() + at, sizeof(T));
    at += sizeof(T);
    return true;
  }
  static uint64_t fnv(const char* data, size_t size) {
    uint64_t hash = 1469598103934665603ULL;
    for (size_t i = 0; i < size; ++i) {
      hash ^= static_cast<unsigned char>(data[i]);
      hash *= 1099511628211ULL;
    }
    return hash;
  }
  // Zero marks a retired slot in the cache, so a live row never hashes to it.
  static uint64_t row_hash(const std::vector<float>& v) {
    return fnv(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(float)) | 1;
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

  static void reserve_graph(faiss::IndexHNSWFlat& base, faiss::IndexIDMap2& map, size_t count,
                            size_t m) {
    auto* storage = dynamic_cast<faiss::IndexFlatCodes*>(base.storage);
    if (!storage || !count) return;
    // At M=32 the expected degree capacity is about 65 slots per row.
    // Reserve an extra eighth, capped by a 32 MiB vector/link budget.
    const size_t links = 2 * m + 2;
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

  using Publish = std::function<bool(const faiss::IndexIDMap2&)>;
  std::unique_ptr<Graph> build(const Rows& rows, std::stop_token stop = {},
                               const Publish& publish = {}, int thread_limit = 1) const {
    auto base = std::make_unique<faiss::IndexHNSWFlat>(
      static_cast<int>(dim_), opt_.m, faiss::METRIC_INNER_PRODUCT);
    base->hnsw.efConstruction = opt_.ef_construction;
    base->hnsw.efSearch = opt_.ef_search;

    auto idmap = std::make_unique<faiss::IndexIDMap2>(base.get());
    reserve_graph(*base, *idmap, rows.size(), static_cast<size_t>(opt_.m));
    idmap->own_fields = true;
    base.release();  // Transfer only after the wrapper constructed successfully.
    // Preserve the original single bulk build on first use. Background work
    // uses smaller batches so close can cancel between FAISS calls.
    constexpr size_t kSlice = 256;
    const size_t batch = stop.stop_possible() ? kSlice : rows.size();
    std::vector<float> vectors;
    std::vector<faiss::idx_t> ids;
    vectors.reserve(batch * dim_);
    ids.reserve(batch);
    auto add_slice = [&] {
      if (stop.stop_possible()) {
        // A running compaction can yield between slices. At the graph
        // limit compaction must make progress before the next flush.
        std::unique_lock lock(mu_);
        if (!publish && !wake_.wait(lock, stop, [this] { return !prefer_flush(); })) return false;
#ifdef _OPENMP
        // Only change the background worker's own OpenMP settings.
        const auto used = pending_rows();
        const int target = used >= capacity() * 2 / 3 ? 3 : used >= capacity() / 3 ? 2 : 1;
        omp_set_num_threads(std::min(thread_limit, target));
#else
        (void)thread_limit;
#endif
      }
      std::unique_lock permit(build_permit_, std::defer_lock);
      if (stop.stop_possible()) permit.lock();
      if (stop.stop_requested()) return false;
      idmap->add_with_ids(static_cast<faiss::idx_t>(ids.size()), vectors.data(), ids.data());
      return true;
    };
    for (const auto& [id, row] : rows) {
      auto normalized = unit(*row);
      vectors.insert(vectors.end(), normalized.begin(), normalized.end());
      ids.push_back(id);
      if (ids.size() == batch) {
        if (!add_slice()) return {};
        const auto built = idmap->id_map.size();
        if (publish && built % 256 == 0 && built < rows.size() && !publish(*idmap)) return {};
        vectors.clear();
        ids.clear();
      }
    }
    if (!ids.empty() && !add_slice()) return {};
    auto result = std::make_unique<Graph>();
    result->mask.resize((idmap->id_map.size() + 63) / 64);
    result->index = std::move(idmap);
    return result;
  }

  bool too_many_retired() const {
    size_t retired = 0;
    for (const auto& g : graphs_) retired += g->retired;
    return retired >= std::max<size_t>(256, raw_.size() / 8);
  }

  bool prefer_flush() const {
    return graphs_.size() < kMaxGraphs && pending_rows() >= capacity() / 3;
  }

  bool needs_compaction() const {
    return graphs_.size() >= kMaxGraphs - 2 || too_many_retired();
  }

  void wait_for_room(std::unique_lock<std::shared_mutex>& lock, size_t count) {
    // Wait before publishing any part of the batch. The worker never needs
    // the database lock and the condition wait releases the index lock.
#ifdef GRAPHENEDB_HNSW_SWEEP
    auto start = SearchTrace::Clock::now();
#endif
    // Let the background worker reach its largest CPU budget (2/3 full)
    // before delaying writers. Ramp from zero at 75% to the measured
    // drain interval at 87.5%. Keep the independent hard limit below.
    const auto used = pending_rows();
    const auto reserve = capacity() / 4;
    const auto start_pacing = capacity() - reserve;
    if (used > start_pacing && count <= kMaxBuffered) {
      const double load = static_cast<double>(used - start_pacing) / reserve;
      const double us = std::min(70000.0, 2 * load * row_us_ * count);
      if (us >= 1) {
        drained_.wait_for(lock, std::chrono::microseconds(static_cast<int64_t>(us)),
                          [&] { return pending_rows() <= start_pacing; });
      }
    }
    drained_.wait(lock, [&] {
      if (graphs_.empty()) return true;
      if (count > kMaxBuffered) return !building_ && graphs_.size() < kMaxGraphs;
      return pending_rows() <= capacity() - count;
    });
#ifdef GRAPHENEDB_HNSW_SWEEP
    benchmark_wait = std::chrono::duration_cast<std::chrono::nanoseconds>(SearchTrace::Clock::now() - start);
#endif
  }

  void retire(uint32_t id) {
    for (auto& g : graphs_) g->retire(id);
    if (prefix_) prefix_->retire(id);
    erase_pending(id);
    std::erase_if(pending_, [](const Block& b) { return b.empty(); });
    drained_.notify_all();
  }

  void invalidate() {
    // Derived state only. A failed allocation or worker startup cannot
    // discard committed rows or let an old candidate supersede them.
    ++generation_;
    row_us_ = 0;
    graphs_.clear();
    prefix_.reset();
    pending_.clear();
    drained_.notify_all();
  }

  // A flush only indexes pending rows. Compaction owns a disjoint range
  // of already published graphs. The flush worker may append while it runs.
  void schedule() {
    if (closing_) return;
    if (can_flush() && !worker_.joinable())
      worker_ = std::jthread([this](std::stop_token stop) { integrate(stop, false); });
    if (needs_compaction() && !compactor_.joinable())
      compactor_ = std::jthread([this](std::stop_token stop) { integrate(stop, true); });
    wake_.notify_all();
  }

  void integrate(std::stop_token stop, bool compact) {
    int thread_limit = 1;
#ifdef _OPENMP
    thread_limit = std::min(omp_get_max_threads(), std::max(1, omp_get_num_procs() - 1));
    omp_set_num_threads(1);
#endif
    std::unique_lock lock(mu_);
    auto ready = [&] {
      if (compact) return needs_compaction() && !prefer_flush();
      return can_flush() && graphs_.size() < kMaxGraphs;
    };
    while (wake_.wait(lock, stop, ready)) {
      if (stop.stop_requested() || closing_) return;
      if (!compact) {
        wake_.wait_for(lock, stop, std::chrono::milliseconds(5), [this] {
          return pending_rows() >= 256;
        });
        if (stop.stop_requested() || closing_) return;
        if (!ready()) continue;
      }
      try {
        Rows snapshot;
        const auto generation = generation_;
        size_t count = 0;
        if (compact) {
          // Reclaim one stale segment or merge just the two smallest.
          // Re-evaluate debt between jobs instead of rebuilding the corpus.
          if (too_many_retired()) {
            auto worst = std::max_element(graphs_.begin(), graphs_.end(), [](auto& a, auto& b) {
              return a->retired < b->retired;
            });
            std::iter_swap(graphs_.begin(), worst);
            count = 1;
          } else {
            count = 2;
            std::partial_sort(graphs_.begin(), graphs_.begin() + count, graphs_.end(),
                              [](auto& a, auto& b) { return a->live_size() < b->live_size(); });
          }
          for (size_t i = 0; i < count; ++i) {
            const auto& g = graphs_[i];
            for (size_t slot = 0; slot < g->index->id_map.size(); ++slot) {
              if (!g->is_member(static_cast<faiss::idx_t>(slot))) continue;
              auto id = static_cast<uint32_t>(g->index->id_map[slot]);
              snapshot.emplace(id, raw_.at(id));
            }
          }
        } else {
          // Amortize graph slots during bursts. Coalescing changes neither
          // the pending capacity nor the 256-row publication interval.
          const size_t limit = prefer_flush() ? 4 * kMaxBuffered : kMaxBuffered;
          snapshot.reserve(std::min(limit, pending_rows()));
          for (const auto& block : pending_) {
            for (auto id : block.ids) {
              snapshot.emplace(id, raw_.at(id));
              if (snapshot.size() == limit) break;
            }
            if (snapshot.size() == limit) break;
          }
          building_ = true;
        }
        lock.unlock();
        auto since = Clock::now();
        Publish publish;
        if (!compact) {
          publish = [&](const faiss::IndexIDMap2& partial) {
            // Clone outside the lock so readers never traverse a graph
            // while FAISS mutates it. A prefix replaces its predecessor.
            auto next = std::make_unique<Graph>();
            std::unique_ptr<faiss::Index> copy(faiss::clone_index(&partial));
            auto* map = dynamic_cast<faiss::IndexIDMap2*>(copy.get());
            if (!map) throw std::runtime_error("FAISS ID map clone failed");
            copy.release();
            next->index.reset(map);
            next->mask.resize((map->id_map.size() + 63) / 64);
            lock.lock();
            if (generation != generation_ || closing_) {
              lock.unlock();
              return false;
            }
            // Appending to IDMap preserves existing slot numbers. Carry
            // forward retirements including writes racing the clone.
            size_t first = 0;
            if (prefix_) {
              first = prefix_->index->id_map.size();
              std::copy(prefix_->mask.begin(), prefix_->mask.end(), next->mask.begin());
              next->retired = prefix_->retired;
            }
            for (size_t i = first; i < map->id_map.size(); ++i) {
              auto id = static_cast<uint32_t>(map->id_map[i]);
              auto it = raw_.find(id);
              if (it == raw_.end() || it->second != snapshot.at(id)) next->retire(id);
              else erase_pending(id);
            }
            std::erase_if(pending_, [](const Block& b) { return b.empty(); });
            record_progress(since, map->id_map.size() - first);
            prefix_.swap(next);
            if (!prefer_flush()) wake_.notify_all();
            drained_.notify_all();
            lock.unlock();
            return true;
          };
        }
        auto next = build(snapshot, stop, publish, thread_limit);
        lock.lock();
        if (stop.stop_requested() || closing_) return;
        if (!compact) building_ = false;
        if (generation == generation_) {
          // Row ownership identifies a particular version, even after ID reuse.
          for (const auto& [id, row] : snapshot) {
            auto it = raw_.find(id);
            if (it == raw_.end() || it->second != row) next->retire(id);
            else if (!compact) erase_pending(id);
          }
          if (compact) {
            graphs_.erase(graphs_.begin(), graphs_.begin() + count);
          } else {
            record_progress(since, snapshot.size() - (prefix_ ? prefix_->index->id_map.size() : 0));
            prefix_.reset();
            std::erase_if(pending_, [](const Block& b) { return b.empty(); });
            if (!pending_.empty()) std::rotate(pending_.begin(), pending_.begin() + 1, pending_.end());
          }
          graphs_.push_back(std::move(next));
          schedule();
        }
        drained_.notify_all();
        lock.unlock();
        snapshot.clear();
        next.reset();
        lock.lock();
      } catch (const std::exception&) {
        if (!lock.owns_lock()) lock.lock();
        if (!compact) building_ = false;
        invalidate();
      }
    }
  }
};

}  // namespace graphene

#endif
