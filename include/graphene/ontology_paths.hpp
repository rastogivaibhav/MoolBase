#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_memory.hpp"

namespace graphene {
// A fresh target requires an O9 witness. Otherwise use the third O5 world.
struct PathRequest {
  ChallengeRequest challenge;
  std::optional<DiscoveryRequest> fresh;
  std::string predicate;
  size_t hops{2};
};
struct PathForecast {
  uint64_t snapshot{};
  std::optional<uint32_t> memory;
  std::array<uint32_t,3> schemas{};
  uint32_t target_schema{};
  std::string predicate, as_of;
  std::vector<Trial> predictions;
  bool operator==(const PathForecast&) const = default;
};
class ConditionalPaths {
 public:
  static std::optional<PathForecast> predict(const GrapheneDB&,const PathRequest&);
  static bool replay(const GrapheneDB&,const PathRequest&,const PathForecast&);
};
}  // namespace graphene
#endif
