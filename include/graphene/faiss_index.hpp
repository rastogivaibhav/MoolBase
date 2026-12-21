#pragma once

#include "graphene/vector_index.hpp"

#ifdef GRAPHENEDB_HAS_FAISS

#include <faiss/IndexHNSW.h>
#include <faiss/IndexIDMap.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <numeric>
#include <unordered_map>
#include <vector>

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
    const bool fresh = raw_.find(id) == raw_.end();
    raw_[id] = vec;
    // The database serializes mutations. Keep initial load and WAL replay
    // lazy so they still use one bulk construction on the first search.
    if (index_ && !dirty_.load(std::memory_order_acquire)) {
      try {
        if (!fresh) retired_.latest[id] = -1;
        auto v = unit(vec);
        const auto label = retired_.new_label(id, index_->ntotal);
        index_->add_with_ids(1, v.data(), &label);
        return Status::ok();
      } catch (const std::exception&) {
        // A failed insertion may have partially modified the derived graph.
        // The committed row remains authoritative and can be reindexed.
        index_.reset();
      }
    }
    dirty_.store(true, std::memory_order_release);
    return Status::ok();
  }

  Status remove(uint32_t id) override {
    if (raw_.erase(id) && index_) retired_.latest[id] = -1;
    return Status::ok();
  }

  std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const override {
    if (query.size() != dim_ || k == 0 || raw_.empty()) return {};

    if (dirty_.load(std::memory_order_acquire)) {
      std::lock_guard<std::mutex> g(build_mu_);
      if (dirty_.load(std::memory_order_relaxed)) {
        const_cast<FaissVectorIndex*>(this)->rebuild();
      }
    }

    if (!index_ || raw_.empty()) return {};

    auto q = unit(query);
    k = std::min(k, raw_.size());
    std::vector<float> distances(k, 0.0f);
    std::vector<faiss::idx_t> labels(k, -1);
    faiss::SearchParametersHNSW params;
    params.efSearch = kEfSearch;
#ifdef GRAPHENEDB_HNSW_SWEEP
    params.efSearch = benchmark_ef_search;
#endif
    if (!retired_.latest.empty()) params.sel = const_cast<LiveLabels*>(&retired_);
    index_->search(1, q.data(), static_cast<faiss::idx_t>(k), distances.data(), labels.data(),
                   params.sel || params.efSearch != kEfSearch ? &params : nullptr);

    std::vector<SearchResult> out;
    out.reserve(k);
    for (size_t i = 0; i < k; ++i) {
      // Heavy deletion can exhaust the traversal before k live hits.
      if (labels[i] < 0 || !retired_.is_member(labels[i])) return exact(q, k);
      out.push_back({static_cast<uint32_t>(labels[i]), static_cast<double>(distances[i])});
    }
    return out;
  }

  const char* name() const override { return "faiss"; }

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
  LiveLabels retired_;

  uint32_t dim_;
  std::unordered_map<uint32_t, std::vector<float>> raw_;
  mutable std::atomic<bool> dirty_{true};
  mutable std::mutex build_mu_;
  std::unique_ptr<faiss::Index> index_;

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
      auto v = unit(vec);
      hits.push_back({id, std::inner_product(v.begin(), v.end(), q.begin(), 0.0)});
    }
    std::partial_sort(hits.begin(), hits.begin() + k, hits.end(), [](const auto& a, const auto& b) {
      return a.score == b.score ? a.node_id < b.node_id : a.score > b.score;
    });
    hits.resize(k);
    return hits;
  }

  void rebuild() {
    auto base = std::make_unique<faiss::IndexHNSWFlat>(
      static_cast<int>(dim_), kHnswM, faiss::METRIC_INNER_PRODUCT);
    base->hnsw.efConstruction = kEfConstruction;
    base->hnsw.efSearch = kEfSearch;

    auto idmap = std::make_unique<faiss::IndexIDMap2>(base.get());
    idmap->own_fields = true;
    base.release();  // Transfer only after the wrapper constructed successfully.
    if (!raw_.empty()) {
      std::vector<float> vectors;
      std::vector<faiss::idx_t> ids;
      vectors.reserve(raw_.size() * static_cast<size_t>(dim_));
      ids.reserve(raw_.size());
      for (const auto& kv : raw_) {
        auto normalized = unit(kv.second);
        vectors.insert(vectors.end(), normalized.begin(), normalized.end());
        ids.push_back(static_cast<faiss::idx_t>(kv.first));
      }
      idmap->add_with_ids(static_cast<faiss::idx_t>(ids.size()), vectors.data(), ids.data());
    }

    index_ = std::move(idmap);
    retired_.latest.clear();
    dirty_.store(false, std::memory_order_release);
  }
};

}  // namespace graphene

#endif
