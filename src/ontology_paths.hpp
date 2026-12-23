#pragma once
#include "ontology_evidence.hpp"

namespace graphene::detail {
struct Paths {
  std::vector<Trial> missing;
  bool cycle{}, opposed{}, chain{};
};
std::optional<Paths> traverse(const Evidence&,const std::string&,const std::string&,
                              size_t hops,size_t& checks,size_t results);
}  // namespace graphene::detail
