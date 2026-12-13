#pragma once

#include "graphene/types.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>

namespace graphene::hex_geometry {

// Explicit bound for the fixed-address physical disk format. Sparse
// coordinates are not restricted by this bound.
inline constexpr uint32_t max_physical_radius = 1000000;

constexpr int64_t abs64(int64_t x) noexcept {
  return x < 0 ? -x : x;
}

// Differences of int32 coordinates (including dq+dr) fit in int64.
constexpr int64_t distance(const LatticeCoord& a, const LatticeCoord& b) noexcept {
  const int64_t dq = int64_t(b.q) - a.q;
  const int64_t dr = int64_t(b.r) - a.r;
  return std::max({abs64(dq), abs64(dr), abs64(dq + dr)});
}

constexpr std::optional<LatticeCoord> neighbor(const LatticeCoord& c, size_t direction) noexcept {
  constexpr std::array<std::array<int32_t, 2>, 6> offsets{{
    {1,0}, {1,-1}, {0,-1}, {-1,0}, {-1,1}, {0,1}
  }};
  if (direction >= offsets.size()) return std::nullopt;
  const int64_t q = int64_t(c.q) + offsets[direction][0];
  const int64_t r = int64_t(c.r) + offsets[direction][1];
  if (q < std::numeric_limits<int32_t>::min() || q > std::numeric_limits<int32_t>::max() ||
      r < std::numeric_limits<int32_t>::min() || r > std::numeric_limits<int32_t>::max())
    return std::nullopt;
  return LatticeCoord{static_cast<int32_t>(q), static_cast<int32_t>(r), c.layer};
}

// Legacy row-major axial disk ordering, without walking previous rows.
constexpr std::optional<uint64_t> axial_ordinal(int32_t q, int32_t r, uint32_t radius) noexcept {
  if (radius > max_physical_radius) return std::nullopt;
  const int64_t R = radius, Q = q, T = r;
  if (std::max({abs64(Q), abs64(T), abs64(Q+T)}) > R) return std::nullopt;
  int64_t prefix;
  if (Q < 0) {
    const auto m = Q+R;
    prefix = m*(R+1) + m*(m-1)/2;
  } else {
    prefix = R*(R+1) + R*(R-1)/2 + Q*(2*R+1) - Q*(Q-1)/2;
  }
  return static_cast<uint64_t>(prefix + T - std::max(-R, -Q-R));
}

} // namespace graphene::hex_geometry
