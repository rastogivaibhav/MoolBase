#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/generic_relation.hpp"
#include <array>

namespace graphene {
struct OntologyRevision {
  uint32_t number{}, node{};
  std::string scope, source;
  RelationOntology relations;
  std::map<std::string, std::set<std::string>> parents, ancestors;
  // SI base exponents followed by the decimal scale exponent.
  std::map<std::string, std::array<int,8>> quantities;
};

class OntologyRegistry {
 public:
  static Status publish(GrapheneDB&, const std::string& scope, uint32_t predecessor,
                        const std::string& source, const std::string& declarations);
  // Latest visible revision. Use an earlier snapshot for historical audits.
  static std::optional<OntologyRevision> load(const GrapheneDB&, const std::string& scope,
                                               uint64_t snapshot);
  static Status ingest(GrapheneDB&, const std::string& scope, uint32_t expected,
                       const std::vector<StrictRelationRecord>&, GenericIngestResult*);
};
}  // namespace graphene
#endif
