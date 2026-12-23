#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_challenge.hpp"
#include <variant>

namespace graphene {
struct OntologyResult {
  uint64_t snapshot{};
  DiscoveryState state{DiscoveryState::Invalid};
  std::variant<DiscoveryBatch,ChallengeBatch> batch;
};

struct OntologyJob {
  std::variant<DiscoveryRequest,ChallengeRequest> request;
 private:
  friend class GrapheneDB;
  bool valid() const;
  std::shared_ptr<const OntologyResult> run(const GrapheneDB&, uint64_t) const;
};
}  // namespace graphene
#endif
