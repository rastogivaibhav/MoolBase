#pragma once

#include <cstdint>
#include <random>
#include <vector>

inline std::vector<float> random_vec(uint32_t dim, uint32_t seed) {
  std::mt19937 rng(seed);
  std::normal_distribution<float> dist(0.0f, 1.0f);
  std::vector<float> out(dim);
  for (auto& v : out) v = dist(rng);
  return out;
}
