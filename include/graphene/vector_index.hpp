#pragma once
#include "graphene/types.hpp"
#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_map>

namespace graphene {

class VectorIndex {
public:
  virtual ~VectorIndex() = default;
  virtual Status add(uint32_t id, const std::vector<float>& vector) = 0;
  virtual Status remove(uint32_t id) = 0;
  virtual std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const = 0;
  virtual const char* name() const = 0;
};

class FlatVectorIndex final : public VectorIndex {
public:
  explicit FlatVectorIndex(uint32_t dimension) : dimension_(dimension) {}

  Status add(uint32_t id, const std::vector<float>& vector) override {
    if (vector.size() != dimension_) return Status::error(ErrorCode::DimensionMismatch, "FlatVectorIndex dimension mismatch");
    const double length = norm(vector);
    if (auto it = slots_.find(id); it != slots_.end()) {
      std::copy(vector.begin(), vector.end(), values_.begin() + it->second * dimension_);
      rows_[it->second].length = length;
      return Status::ok();
    }
    const size_t slot = rows_.size();
    values_.insert(values_.end(), vector.begin(), vector.end());
    try {
      rows_.push_back({id, length});
      slots_.emplace(id, slot);
    } catch (...) {
      rows_.resize(slot);
      values_.resize(slot * dimension_);
      throw;
    }
    return Status::ok();
  }

  Status remove(uint32_t id) override {
    auto it = slots_.find(id);
    if (it == slots_.end()) return Status::ok();
    const size_t slot = it->second, last = rows_.size() - 1;
    if (slot != last) {
      std::copy_n(values_.begin() + last * dimension_, dimension_, values_.begin() + slot * dimension_);
      rows_[slot] = rows_.back();
      slots_.at(rows_[slot].id) = slot;
    }
    slots_.erase(it);
    rows_.pop_back();
    values_.resize(last * dimension_);
    return Status::ok();
  }

  std::vector<SearchResult> search(const std::vector<float>& query, size_t k) const override {
    if (query.size() != dimension_ || k == 0) return {};
    const double query_norm = norm(query);
    if (query_norm == 0) return {};
    auto better = [](const SearchResult& lhs, const SearchResult& rhs) {
      if (lhs.score != rhs.score) return lhs.score > rhs.score;
      return lhs.node_id < rhs.node_id;
    };
    std::vector<SearchResult> scored;
    scored.reserve(std::min(k, rows_.size()));
    for (size_t slot = 0; slot < rows_.size(); ++slot) {
      const auto& row = rows_[slot];
      if (row.length == 0) continue;
      const float* values = values_.data() + slot * dimension_;
      double dot = 0.0;
      for (size_t i = 0; i < query.size(); ++i)
        dot += static_cast<double>(query[i]) * values[i];
      SearchResult candidate{row.id, dot / (query_norm * row.length)};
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

  const char* name() const override { return "flat"; }

private:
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
  std::vector<float> values_;
  std::vector<Row> rows_;
  std::unordered_map<uint32_t, size_t> slots_;
};

} // namespace graphene
