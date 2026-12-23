#pragma once
#include "graphene/ontology_idle.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace domains {
using namespace graphene;
namespace fs = std::filesystem;
using Pair = std::pair<size_t,size_t>;
using Links = std::set<Pair>;
struct World {
  std::string name;
  Links direct, truth;
  std::map<uint32_t,size_t> index;
};
inline const std::string instant = "2026-01-01T00:00:00Z";
inline const std::string schema = "class item\nrelation r item item direct\nrelation no item item direct";

inline void require(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
inline void check(Status status) { if (!status) throw std::runtime_error(status.message); }

inline World read(std::istream& input) {
  World w;
  for (size_t i = 0; i < 12; ++i) {
    std::string name,links,labels;
    input >> name >> links >> labels;
    require(input && links.size() == 12 && labels.size() == 12 &&
            (links+labels).find_first_not_of("01") == std::string::npos,"bad fixture");
    if (!i) w.name = name;
    for (size_t j = 0; j < 12; ++j) {
      if (links[j] == '1') w.direct.emplace(i,j);
      if (labels[j] == '1') w.truth.emplace(i,j);
    }
  }
  return w;
}

inline void ingest(GrapheneDB& db,World& w,const Links& pairs,std::string relation = "r",
                   std::string until = {}) {
  std::vector<StrictRelationRecord> rows;
  for (auto [i,j] : pairs) {
    auto a = std::to_string(i), b = std::to_string(j);
    GenericRelationRecord f{a,relation,b,"item","item",w.name};
    f.valid_until = until;
    rows.push_back({f,a,b});
  }
  GenericIngestResult out;
  check(OntologyRegistry::ingest(db,w.name,1,rows,&out));
  for (const auto& [key,id] : out.entity_nodes) w.index[id] = std::stoul(key);
}

inline std::shared_ptr<const OntologyResult> wait(GrapheneDB& db) {
  using namespace std::chrono_literals;
  auto deadline = std::chrono::steady_clock::now()+60s;
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto r = db.ontology_result()) {
      require(r->state == DiscoveryState::Complete,"incomplete job");
      return r;
    }
    require(db.cognition_status().state != CognitiveBackgroundState::Failed,"worker failed");
    std::this_thread::sleep_for(5ms);
  }
  throw std::runtime_error("worker timeout");
}

inline Links predictions(const World& w,const Candidate& c) {
  require(c.property == Property::Transitive && c.verdict == Verdict::Unresolved,"unsafe verdict");
  Links result;
  for (const auto& t : c.trials.back()) {
    if (t.confirmation) continue;
    Pair pair{w.index.at(t.from),w.index.at(t.to)};
    require(!t.opposition && !w.direct.count(pair) && result.insert(pair).second,"leak or duplicate");
  }
  require(!result.empty(),"no blind predictions");
  for (auto pair : result) require(w.truth.count(pair),"incorrect prediction");
  return result;
}
}  // namespace domains
