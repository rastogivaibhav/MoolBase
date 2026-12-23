#pragma once
#include "graphene/ontology_challenge.hpp"
#include "graphene/ontology_discovery.hpp"

namespace graphene::detail {
struct Evidence {
  OntologyRevision schema;
  std::vector<Edge> active;
};
DiscoveryState read_evidence(const GrapheneDB&, const DiscoveryRequest&, uint64_t, Evidence&,
                             bool reject_self = false);
bool apply_supported(const ChallengeRequest&,const ChallengeBatch&,const Evidence&,
                     size_t,size_t,std::vector<Candidate>&);
}  // namespace graphene::detail
