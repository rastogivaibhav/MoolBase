#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/semantic_deduction.hpp"
#include "graphene/hypokosh.hpp"
#include "graphene/model_world.hpp"

namespace graphene {
struct DiscoveryRequest {
  std::string scope;
  uint32_t revision{};
  std::string as_of;
  size_t max_slots{4096}, max_checks{2048}, max_results{256};
  bool operator==(const DiscoveryRequest&) const = default;
};
enum class DiscoveryState { Invalid, Exhausted, Complete };
struct DiscoveryBatch {
  DiscoveryState state{DiscoveryState::Invalid};
  uint64_t snapshot{};
  size_t checks{};
  std::vector<SemanticProof> proofs;
  ModelWorld world;
};
}  // namespace graphene
#endif
