#pragma once
#include "graphene/types.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <unordered_map>
#if defined(__linux__)
#include <sys/mman.h>
#endif

#if (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER)
#include <immintrin.h>
#define GRAPHENEDB_FLAT_AVX2_DISPATCH
#endif

namespace graphene {

class VectorIndex {
public:
  virtual ~VectorIndex() = default;
  virtual Status add(uint32_t id, const std::vector<float>& vector) = 0;
  virtual Status remove(uint32_t id) = 0;
  virtual std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const = 0;
  virtual const char* name() const = 0;

  // Best k rows that pass the predicate. Backends without a filtered scan widen
  // their candidate window until enough rows pass or the index is exhausted.
  virtual std::vector<SearchResult> search_filtered(
      const std::vector<float>& query, size_t k,
      const std::function<bool(uint32_t)>& allowed) const {
    std::vector<SearchResult> out;
    if (k == 0) return out;
    for (size_t window = std::max<size_t>(k, 16);; window *= 4) {
      const auto hits = search(query, window);
      out.clear();
      for (const auto& hit : hits)
        if (out.size() < k && allowed(hit.node_id)) out.push_back(hit);
      if (out.size() == k || hits.size() < window) return out;
    }
  }
};

class FlatVectorIndex final : public VectorIndex {
public:
  explicit FlatVectorIndex(uint32_t dimension) : dimension_(dimension) {}

  Status add(uint32_t id, const std::vector<float>& vector) override {
    if (vector.size() != dimension_) return Status::error(ErrorCode::DimensionMismatch, "FlatVectorIndex dimension mismatch");
    const double length = norm(vector);
    if (auto it = slots_.find(id); it != slots_.end()) {
      std::copy(vector.begin(), vector.end(), data_at(it->second));
      rows_[it->second].length = length;
      return Status::ok();
    }
    const size_t slot = rows_.size();
    // Fixed-size blocks avoid copying the entire corpus during growth.
    const bool grow = slot % block_rows_ == 0;
    if (grow) blocks_.emplace_back();
    auto& block = blocks_.back();
    try {
      if (grow) block.reserve(block_rows_ * dimension_);
      block.insert(block.end(), vector.begin(), vector.end());
      rows_.push_back({id, length});
      slots_.emplace(id, slot);
    } catch (...) {
      rows_.resize(slot);
      if (grow) blocks_.pop_back();
      else block.resize((slot % block_rows_) * dimension_);
      throw;
    }
    return Status::ok();
  }

  Status remove(uint32_t id) override {
    auto it = slots_.find(id);
    if (it == slots_.end()) return Status::ok();
    const size_t slot = it->second, last = rows_.size() - 1;
    if (slot != last) {
      std::copy_n(data_at(last), dimension_, data_at(slot));
      rows_[slot] = rows_.back();
      slots_.at(rows_[slot].id) = slot;
    }
    slots_.erase(it);
    rows_.pop_back();
    if (last % block_rows_ == 0) blocks_.pop_back();
    else blocks_.back().resize((last % block_rows_) * dimension_);
    return Status::ok();
  }

  std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const override {
    return scan(query, k, nullptr);
  }

  std::vector<SearchResult> search_filtered(
      const std::vector<float>& query, size_t k,
      const std::function<bool(uint32_t)>& allowed) const override {
    return scan(query, k, &allowed);
  }

private:
  std::vector<SearchResult> scan(const std::vector<float>& query, size_t k,
                                 const std::function<bool(uint32_t)>* allowed) const {
    if (query.size() != dimension_ || k == 0) return {};
    const double query_norm = norm(query);
    if (query_norm == 0) return {};
    auto better = [](const SearchResult& lhs, const SearchResult& rhs) {
      if (lhs.score != rhs.score) return lhs.score > rhs.score;
      return lhs.node_id < rhs.node_id;
    };
    std::vector<SearchResult> scored;
    scored.reserve(std::min(k, rows_.size()));
#ifdef GRAPHENEDB_FLAT_AVX2_DISPATCH
    const bool screen = dimension_ >= 32 && k < rows_.size() && __builtin_cpu_supports("avx2");
    // Float products are exact in double. Each reduction has absolute error
    // bounded by gamma_n * sum(abs(q_i*v_i)). Cauchy-Schwarz bounds that
    // sum by the norm product. Allow for both orders and rounded division.
    const double margin = 8.0 * dimension_ * std::numeric_limits<double>::epsilon();
    // Each of 32 float lanes accumulates at most floor(d/32) terms.
    // Allow 40 more roundings for products, reduction and up to 31 tail
    // terms. For d <= 65536, 4*m*epsilon safely exceeds gamma_m and
    // the scalar double error. The norm bounds exclude float overflow
    // and keep even d flushed subnormal terms negligible after scaling.
    const bool narrow = dimension_ <= 65536 && ordinary_norm(query_norm);
    const double float_margin = 4.0 * (dimension_ / 32 + 40) * std::numeric_limits<float>::epsilon();
#endif
    size_t block = 0, offset = 0;
    for (size_t slot = 0; slot < rows_.size(); ++slot) {
      const auto& row = rows_[slot];
      const float* values = blocks_[block].data() + offset;
      offset += dimension_;
      if (offset == blocks_[block].size()) {
        offset = 0;
        ++block;
      }
      if (row.length == 0) continue;
      if (allowed && !(*allowed)(row.id)) continue;
      const double denominator = query_norm * row.length;
#ifdef GRAPHENEDB_FLAT_AVX2_DISPATCH
      // Only reject clear losers. Score every contender in the original order
      // so close scores, exact ties and reported cosine values are unchanged.
      if (screen && scored.size() == k) {
        if (narrow && ordinary_norm(row.length)) {
          const double cutoff = (scored.front().score - float_margin) * denominator;
          if (screen_dot(query.data(), values, dimension_) < cutoff) continue;
        } else if (dot_avx2(query.data(), values, dimension_) / denominator < scored.front().score - margin) {
          continue;
        }
      }
#endif
      double dot = 0.0;
      for (size_t i = 0; i < query.size(); ++i)
        dot += static_cast<double>(query[i]) * values[i];
      SearchResult candidate{row.id, dot / denominator};
      if (scored.size() < k) {
        scored.push_back(candidate);
        std::push_heap(scored.begin(), scored.end(), better);
      } else if (better(candidate, scored.front())) {
        std::pop_heap(scored.begin(), scored.end(), better);
        scored.back() = candidate;
        std::push_heap(scored.begin(), scored.end(), better);
      }
    }
    std::sort(scored.begin(), scored.end(), better);
    return scored;
  }

public:
  const char* name() const override { return "flat"; }

private:
#ifdef GRAPHENEDB_FLAT_AVX2_DISPATCH
  static bool ordinary_norm(double length) {
    return length >= 1e-12 && length <= 1e12;
  }

  // This estimate can only exclude a candidate. Never return it as a score.
  __attribute__((target("avx2")))
  static float screen_dot(const float* a, const float* b, size_t n) {
    __m256 sums[4] = {};
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
      for (size_t j = 0; j < 4; ++j) {
        const auto x = _mm256_loadu_ps(a + i + 8 * j);
        const auto y = _mm256_loadu_ps(b + i + 8 * j);
        sums[j] = _mm256_add_ps(sums[j], _mm256_mul_ps(x, y));
      }
    }
    const auto total = _mm256_add_ps(_mm256_add_ps(sums[0], sums[1]),
                                     _mm256_add_ps(sums[2], sums[3]));
    auto pairs = _mm_add_ps(_mm256_castps256_ps128(total), _mm256_extractf128_ps(total, 1));
    float lanes[4];
    _mm_storeu_ps(lanes, pairs);
    float dot = (lanes[0] + lanes[1]) + (lanes[2] + lanes[3]);
    for (; i < n; ++i) dot += a[i] * b[i];
    return dot;
  }

  __attribute__((target("avx2")))
  static double dot_avx2(const float* a, const float* b, size_t n) {
    __m256d sums[4] = {};
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
      for (size_t j = 0; j < 4; ++j) {
        const auto x = _mm256_cvtps_pd(_mm_loadu_ps(a + i + 4 * j));
        const auto y = _mm256_cvtps_pd(_mm_loadu_ps(b + i + 4 * j));
        sums[j] = _mm256_add_pd(sums[j], _mm256_mul_pd(x, y));
      }
    }
    const auto total = _mm256_add_pd(_mm256_add_pd(sums[0], sums[1]),
                                     _mm256_add_pd(sums[2], sums[3]));
    double lanes[4];
    _mm256_storeu_pd(lanes, total);
    double dot = (lanes[0] + lanes[1]) + (lanes[2] + lanes[3]);
    for (; i < n; ++i) dot += static_cast<double>(a[i]) * b[i];
    return dot;
  }
#undef GRAPHENEDB_FLAT_AVX2_DISPATCH
#endif
  uint32_t dimension_;
  static double norm(const std::vector<float>& values) {
    double sum = 0;
    for (float x : values) sum += static_cast<double>(x) * x;
    return std::sqrt(sum);
  }
  struct Row {
    uint32_t id;
    double length;
  };
  // Reserve at most 16 MiB per block, or one row if larger.
  size_t block_rows_ = std::clamp<size_t>(4194304 / std::max(1u, dimension_), 1, 8192);
  // Keep SIMD loads within cache lines for dimensions divisible by 16.
  template<class T>
  struct CacheAligned {
    using value_type = T;
    CacheAligned() = default;
    template<class U> CacheAligned(const CacheAligned<U>&) noexcept {}
    static constexpr size_t page = 2 * 1024 * 1024;
    static std::align_val_t alignment(size_t n) noexcept {
#if defined(__linux__) && defined(MADV_HUGEPAGE)
      if (n >= page / sizeof(T)) return std::align_val_t{page};
#else
      (void)n;
#endif
      return std::align_val_t{64};
    }
    T* allocate(size_t n) {
      if (n > std::numeric_limits<size_t>::max() / sizeof(T)) throw std::bad_array_new_length();
      auto* p = static_cast<T*>(::operator new(n * sizeof(T), alignment(n)));
#if defined(__linux__) && defined(MADV_HUGEPAGE)
      // Hint only for complete private pages. Ordinary pages remain valid
      // when the host declines transparent huge pages.
      const size_t bytes = n * sizeof(T) / page * page;
      if (bytes) (void)::madvise(p, bytes, MADV_HUGEPAGE);
#endif
      return p;
    }
    void deallocate(T* p, size_t n) noexcept {
      ::operator delete(p, alignment(n));
    }
    bool operator==(const CacheAligned&) const noexcept = default;
  };
  std::vector<std::vector<float, CacheAligned<float>>> blocks_;
  const float* data_at(size_t slot) const {
    return blocks_[slot / block_rows_].data() + (slot % block_rows_) * dimension_;
  }
  float* data_at(size_t slot) {
    return blocks_[slot / block_rows_].data() + (slot % block_rows_) * dimension_;
  }
  friend class GrapheneDB;
  std::span<const float> stored_vector(uint32_t id) const {
    return {data_at(slots_.at(id)), dimension_};
  }
  std::vector<Row> rows_;
  std::unordered_map<uint32_t, size_t> slots_;
};

} // namespace graphene
