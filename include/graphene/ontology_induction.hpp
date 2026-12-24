#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_discovery.hpp"
#include <tuple>

namespace graphene {
using ConditionalLink = std::tuple<std::string,uint32_t,uint32_t>;
struct InductionRequest {
  DiscoveryRequest evidence;
  // Opaque target -> explicit denial. No body predicates are supplied.
  std::map<std::string,std::string> targets;
  bool operator==(const InductionRequest&) const = default;
};
struct InductionBatch {
  DiscoveryState state{DiscoveryState::Invalid};
  uint64_t snapshot{};
  size_t checks{};
  std::vector<size_t> round_sizes;
  bool saturated{};
  std::vector<uint32_t> premises;
  std::map<std::string,std::pair<std::string,std::string>> rules;
  std::set<ConditionalLink> predictions;
};
InductionBatch induce(const GrapheneDB&,const InductionRequest&);
// One round. Require a canonical single-valued lookup with finite validity.
InductionBatch induce_dated(const GrapheneDB&,const InductionRequest&,const std::string& lookup);
// Host-supplied provenance identifiers, not proof of source independence.
struct Corroboration {
  std::string lookup, primary, secondary;
  bool operator==(const Corroboration&) const = default;
};
InductionBatch induce_corroborated(const GrapheneDB&,const InductionRequest&,const Corroboration&);
InductionBatch induce_rounds(const GrapheneDB&,const InductionRequest&,size_t limit);
}  // namespace graphene
#endif
