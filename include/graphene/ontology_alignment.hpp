#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_paths.hpp"

namespace graphene {
struct AlignmentWorld {
  DiscoveryRequest request;
  // Optional within-world denials only. No shared predicate names required.
  std::map<std::string,std::string> negatives;
};
struct AlignmentRequest {
  std::array<AlignmentWorld,3> worlds;  // two complete examples, one partial target
};
struct OrderHypothesis {
  uint64_t snapshot{};
  std::array<uint32_t,3> schemas{};
  std::array<std::string,3> predicates;
  std::array<std::vector<uint32_t>,3> evidence;
  std::string as_of;
  std::vector<Trial> predictions;
  bool operator==(const OrderHypothesis&) const = default;
};
class StructuralAlignment {
 public:
  static std::optional<OrderHypothesis> propose(const GrapheneDB&,const AlignmentRequest&);
  static bool replay(const GrapheneDB&,const AlignmentRequest&,const OrderHypothesis&);
};
}  // namespace graphene
#endif
