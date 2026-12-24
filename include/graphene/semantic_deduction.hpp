#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_registry.hpp"

namespace graphene {
// Conditional on the supplied evidence. No result grants authority.
struct SemanticProof {
  std::string scope, schema_source, predicate, type, as_of;
  uint64_t snapshot{};
  uint32_t revision{}, schema_node{}, subject{}, object{};
  std::vector<uint32_t> premises, path;
  std::vector<std::string> rules, sources, valid_from, valid_until, classes;
  bool operator==(const SemanticProof&) const = default;
};

struct ProductProof {
  uint32_t revision{}, schema_node{};
  std::string scope, schema_source, output;
  std::vector<CognitiveInputs> rows;
  CognitiveDeduction deduction;
};

class SemanticDeduction {
 public:
  // Supply up to 256 distinct active edges. Empty predicate selects
  // classification of subject against type, using one incident edge.
  static std::optional<SemanticProof> prove(const GrapheneDB&, const std::string& scope,
      uint32_t revision, const std::string& as_of, const std::vector<uint32_t>& evidence,
      uint32_t subject, const std::string& predicate, uint32_t object,
      const std::string& type = {});
  static bool replay(const GrapheneDB&, const SemanticProof&, const std::string& now);
  static std::optional<ProductProof> product(const GrapheneDB&, const std::string& scope,
      uint32_t revision, const std::string& output, const std::vector<CognitiveInputs>&);
  static bool replay(const GrapheneDB&, const ProductProof&);
};
}  // namespace graphene
#endif
