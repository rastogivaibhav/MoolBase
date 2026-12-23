#pragma once
#include "graphene/ontology_induction.hpp"

namespace graphene::detail {
// Private to one call or worker. Only direct evidence participates in fit.
struct InductionSession {
  InductionBatch result;
  std::map<std::string,std::set<std::pair<uint32_t,uint32_t>>> facts;
  bool advance(const GrapheneDB&,const InductionRequest&,size_t limit);
};
}  // namespace graphene::detail
