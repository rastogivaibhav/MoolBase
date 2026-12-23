#include "graphene/ontology_discovery.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace graphene;
namespace fs = std::filesystem;
static void require(bool ok) { if (!ok) throw std::runtime_error("discovery invariant"); }
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }
int main() {
  auto path = fs::temp_directory_path() /
      ("discover-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  DBOptions opt;
  opt.dimension = 8;
  GrapheneDB db;
  check(db.open(path,opt));
  const std::string schema = "class leaf\nclass mid\nclass thing\nsub leaf mid\nsub mid thing\n"
      "relation in thing thing transitive\nrelation near thing thing symmetric\n"
      "relation causes thing thing direct\ninverse causes caused_by";
  std::vector<StrictRelationRecord> rows;
  auto add = [&](std::string a,std::string rel,std::string b) {
    GenericRelationRecord f{a,rel,b,"leaf","leaf","input"};
    f.valid_until = "2026-02-01T00:00:00Z";
    rows.push_back({f,a,b});
  };
  add("A","in","B");
  add("B","in","C");
  add("C","in","D");
  add("A","near","D");
  add("B","causes","C");
  GenericIngestResult out;
  for (auto scope : {"other","graph"}) {
    check(OntologyRegistry::publish(db,scope,0,"test",schema));
    check(OntologyRegistry::ingest(db,scope,1,rows,&out));
  }
  std::map<uint32_t,std::string> names;
  for (const auto& [name,id] : out.entity_nodes) names[id] = name;
  DiscoveryRequest q{"graph",1,"2026-01-01T00:00:00Z"};
  HypoKoshEngine engine(db);
  const auto snap = db.snapshot();
  auto result = engine.discover_semantics(q);
  require(result.state == DiscoveryState::Complete && result.world.nodes().size() == 13);
  std::set<std::string> expected{"A in C","A in D","B in D","D near A","C caused_by B"};
  for (auto& [id,name] : names) {
    expected.insert(name+" mid");
    expected.insert(name+" thing");
  }
  for (const auto& p : result.proofs) {
    auto label = names.at(p.subject)+" "+(p.type.empty() ? p.predicate+" "+names.at(p.object) : p.type);
    require(expected.erase(label) == 1);
  }
  require(expected.empty() && snap == db.snapshot() && db.edge_count() == 10);
  for (const auto& n : result.world.nodes())
    require(n.status == ModelWorldStatus::Proposed && n.origin == EdgeOrigin::Hypothetical);
  for (auto limit : {&DiscoveryRequest::max_slots,&DiscoveryRequest::max_checks,&DiscoveryRequest::max_results}) {
    auto tiny = q;
    tiny.*limit = 1;
    auto batch = engine.discover_semantics(tiny);
    require(batch.state == DiscoveryState::Exhausted && batch.proofs.empty() && batch.world.nodes().empty());
  }
  check(db.close());
  check(db.open(path,opt));
  require(engine.discover_semantics(q).proofs == result.proofs);
  auto late = q;
  late.as_of = "2027-01-01T00:00:00Z";
  auto expired = engine.discover_semantics(late);
  require(expired.state == DiscoveryState::Complete && expired.proofs.empty());
  check(db.delete_node(out.entity_nodes.at("B")));
  require(engine.discover_semantics(q).proofs.size() == 7);
  check(OntologyRegistry::publish(db,"graph",1,"test",schema));
  require(engine.discover_semantics(q).state == DiscoveryState::Invalid);
  q.revision = 2;
  require(engine.discover_semantics(q).proofs.empty());
  check(db.close());
  fs::remove_all(path);
  std::cout << "13/13 discoveries, zero extras, 7 retained after retirement\n";
}
