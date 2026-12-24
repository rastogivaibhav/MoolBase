#include "graphene/ontology_challenge.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace graphene;
namespace fs = std::filesystem;
static void require(bool ok) { if (!ok) throw std::runtime_error("challenge invariant"); }
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }

int main() {
  auto path = fs::temp_directory_path() /
      ("challenge-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  DBOptions opt;
  opt.dimension = 8;
  GrapheneDB db;
  check(db.open(path,opt));
  const std::string schema = "class item\nrelation peer item item direct\n"
      "relation not_peer item item direct\nrelation inside item item direct\n"
      "relation outside item item direct";
  const std::string now = "2026-01-01T00:00:00Z";
  uint32_t retire = 0;
  auto seed = [&](std::string scope,std::string source,int kind) {
    check(OntologyRegistry::publish(db,scope,0,"fixture",schema));
    std::vector<StrictRelationRecord> rows;
    auto add = [&](std::string a,std::string rel,std::string b) {
      GenericRelationRecord f{a,rel,b,"item","item",source};
      f.valid_until = "2026-02-01T00:00:00Z";
      rows.push_back({f,a,b});
    };
    add("B","peer","A");
    add("D","inside","E");
    add("C","inside","D");
    if (kind == 1 || kind == 3) {
      add("A","peer","B");
      add("C","inside","E");
    }
    if (kind >= 2) {
      add("A","not_peer","B");
      add("C","outside","E");
    }
    GenericIngestResult out;
    check(OntologyRegistry::ingest(db,scope,1,rows,&out));
    if (scope == "train") retire = out.entity_nodes.at("A");
  };
  seed("train","one",1);
  seed("replica","two",1);
  seed("yes","three",1);
  seed("no","four",2);
  seed("unknown","five",0);
  seed("both","six",3);
  seed("leak","one",1);
  DialecticEngine engine(db);
  ChallengeRequest q;
  q.worlds = {DiscoveryRequest{"train",1,now},DiscoveryRequest{"replica",1,now},
              DiscoveryRequest{"yes",1,now}};
  q.negatives = {{"peer","not_peer"},{"inside","outside"}};
  auto snap = db.snapshot();
  auto test = [&](std::string holdout,Verdict expected) {
    q.worlds[2].scope = holdout;
    auto batch = engine.challenge_properties(q);
    require(batch.state == DiscoveryState::Complete && batch.candidates.size() == 2);
    for (const auto& c : batch.candidates) {
      require(c.verdict == expected);
      require((c.predicate == "peer" && c.property == Property::Symmetric) ||
              (c.predicate == "inside" && c.property == Property::Transitive));
      for (const auto& trials : c.trials) require(!trials.empty());
    }
    return batch.candidates;
  };
  auto original = test("yes",Verdict::Supported);
  test("no",Verdict::Refuted);
  test("unknown",Verdict::Unresolved);
  test("both",Verdict::Refuted);
  require(db.snapshot() == snap);
  for (auto bad : {"train","leak"}) {
    q.worlds[2].scope = bad;
    require(engine.challenge_properties(q).state == DiscoveryState::Invalid);
  }
  q.worlds[2].scope = "yes";
  auto tiny = q;
  tiny.worlds[2].max_checks = 1;
  auto failed = engine.challenge_properties(tiny);
  require(failed.state == DiscoveryState::Exhausted && failed.candidates.empty());
  auto late = q;
  for (auto& w : late.worlds) w.as_of = "2027-01-01T00:00:00Z";
  auto expired = engine.challenge_properties(late);
  require(expired.state == DiscoveryState::Complete && expired.candidates.empty());
  check(db.close());
  check(db.open(path,opt));
  require(test("yes",Verdict::Supported) == original);
  check(db.delete_node(retire));
  auto reduced = engine.challenge_properties(q);
  require(reduced.candidates.size() == 1 && reduced.candidates.front().predicate == "inside");
  check(OntologyRegistry::publish(db,"replica",1,"replacement",schema));
  require(engine.challenge_properties(q).state == DiscoveryState::Invalid);
  check(db.close());
  fs::remove_all(path);
  std::cout << "8/8 held-out verdicts, no durable promotion\n";
}
