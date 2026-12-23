#pragma once
#include "ontology_domains.hpp"
#include "graphene/ontology_probe.hpp"

namespace domains {
struct ProbeFixture {
  std::array<World,3> worlds;
  ProbeRequest q;
  size_t target;
  explicit ProbeFixture(const char* file,size_t k) : target(k) {
    std::ifstream stream(file);
    for (auto& w : worlds) w = read(stream);
    for (size_t i = 0; i < 3; ++i)
      q.alignment.worlds[i].request = {worlds[(k+i+1)%3].name,1,instant};
    q.answers = {"labels",1,instant};
  }

  void seed(GrapheneDB& db) {
    for (size_t i = 0; i < 3; ++i) {
      auto& w = worlds[i];
      auto predicate = "p"+std::to_string(i);
      check(OntologyRegistry::publish(db,w.name,0,"fixture",
            "class item\nrelation "+predicate+" item item direct"));
      ingest(db,w,i == target ? w.direct : w.truth,predicate);
    }
    check(OntologyRegistry::publish(db,"labels",0,"control",
          "class item\nrelation yes item item direct\nrelation no item item direct"));
  }

  Pair pair(const Trial& t) const {
    const auto& index = worlds[target].index;
    return {index.at(t.from),index.at(t.to)};
  }

  uint32_t answer(GrapheneDB& db,const OrderHypothesis& h,const Trial& t,bool value,
                  std::string source = "oracle",std::string until = {}) const {
    const auto& name = h.predicates.back();
    GenericRelationRecord f{name,value ? "yes" : "no",name,"item","item",source};
    f.valid_until = until;
    auto a = SemanticProbe::endpoint(h.schemas.back(),t.from);
    auto b = SemanticProbe::endpoint(h.schemas.back(),t.to);
    GenericIngestResult result;
    check(OntologyRegistry::ingest(db,"labels",1,{{f,a,b}},&result));
    return result.inserted_edges.at(0);
  }
};
}  // namespace domains
