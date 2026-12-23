#pragma once
#include "graphene/ontology_discovery.hpp"

namespace graphene::detail {
struct Evidence {
  OntologyRevision schema;
  std::vector<Edge> active;
};
DiscoveryState read_evidence(const GrapheneDB&, const DiscoveryRequest&, uint64_t, Evidence&);
}  // namespace graphene::detail
