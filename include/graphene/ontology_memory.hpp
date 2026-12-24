#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_idle.hpp"

namespace graphene {
struct ConditionalForecast {
  uint32_t memory_node{};
  uint64_t snapshot{};
  std::array<uint32_t,3> training_schemas{};
  uint32_t target_schema{};
  std::vector<Candidate> candidates;
};

class OntologyMemory {
 public:
  // Supply the original three-scope contract and a fresh target with its
  // evaluation instant. Returns no result if the witness cannot be replayed.
  static std::optional<ConditionalForecast> forecast(const GrapheneDB&,
      const ChallengeRequest&,const DiscoveryRequest&);
 private:
  friend class GrapheneDB;
  static Status retain(GrapheneDB&,const ChallengeRequest&,OntologyResult&);
};
}  // namespace graphene
#endif
