#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace rc5 {
inline std::vector<float> vec(uint32_t dim, uint32_t family, uint32_t slot) {
  std::vector<float> out(dim);
  const float base = static_cast<float>((family % 700u) + 1u) * 0.0015f;
  const float slot_shift = static_cast<float>(slot) * 0.00025f;
  for (uint32_t i = 0; i < dim; ++i) {
    out[i] = base + slot_shift + static_cast<float>((i + 3u) * ((family % 11u) + 5u)) * 0.00006f;
  }
  return out;
}

inline double percentile(std::vector<double> values, double p) {
  if (values.empty()) return 0.0;
  std::sort(values.begin(), values.end());
  size_t idx = static_cast<size_t>((p / 100.0) * static_cast<double>(values.size() - 1));
  return values[idx];
}
}  // namespace rc5
