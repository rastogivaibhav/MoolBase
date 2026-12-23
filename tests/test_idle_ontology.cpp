#include "graphene/ontology_idle.hpp"
#include <chrono>
#include <stdexcept>
#include <thread>

using namespace graphene;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }
static void require(bool ok) { if (!ok) throw std::runtime_error("idle ontology invariant"); }

static void await_state(GrapheneDB& db,CognitiveBackgroundState state) {
  const auto end = std::chrono::steady_clock::now()+30s;
  while (db.cognition_status().state != state) {
    require(std::chrono::steady_clock::now() < end);
    std::this_thread::sleep_for(5ms);
  }
}

int main() {
  using State = CognitiveBackgroundState;
  auto path = fs::temp_directory_path() /
      ("ontology-idle-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  DBOptions options;
  options.dimension = 8;
  options.fsync_on_commit = true;
  check(db.open(path,options));
  const std::string schema = "class place\nrelation in place place transitive\n"
      "relation peer place place direct\nrelation opposed place place direct";
  const std::string now = "2026-01-01T00:00:00Z";
  DiscoveryRequest q{"one",1,now};
  auto ingest = [&](std::string scope,std::string a,std::string name,std::string b) {
    GenericIngestResult out;
    check(OntologyRegistry::ingest(db,scope,1,{{{a,name,b,"place","place",scope},a,b}},&out));
    return out.entity_nodes.at(a);
  };
  check(OntologyRegistry::publish(db,"one",0,"fixture",schema));
  ingest("one","A","in","B");
  auto middle = ingest("one","B","in","C");
  auto snap = db.snapshot();
  require(!db.ontology_result() && db.cognition_status().state == State::Stopped);
  require(!db.start_ontology({q},1,10));
  check(db.start_ontology({q},30,5));
  require(!db.start_cognition() && !db.start_ontology({q}));
  auto get = [&] {
    await_state(db,State::Quiescent);
    auto r = db.ontology_result();
    require(r && r->snapshot == db.snapshot() && r->state == DiscoveryState::Complete);
    return std::get<DiscoveryBatch>(r->batch).proofs;
  };
  auto initial = get();
  require(initial.size() == 1 && snap == db.snapshot());
  std::this_thread::sleep_for(120ms);
  require(db.cognition_status().cycles == 1);
  ingest("one","C","in","D");
  // Even if the worker already finished, the previous snapshot must not leak.
  auto cached = db.ontology_result();
  require(!cached || cached->snapshot == db.snapshot());
  auto wait_fresh = [&] {
    auto deadline = std::chrono::steady_clock::now()+30s;
    while (!db.ontology_result()) {
      require(std::chrono::steady_clock::now() < deadline);
      std::this_thread::sleep_for(5ms);
    }
    return get();
  };
  auto expanded = wait_fresh();
  require(expanded.size() == 3);
  check(db.close());
  require(!db.ontology_result());
  check(db.open(path,options));
  require(!db.ontology_result());
  auto tiny = q;
  tiny.max_results = 1;
  check(db.start_ontology({tiny},20,5));
  await_state(db,State::BudgetLimited);
  auto limited = db.ontology_result();
  require(limited && std::get<DiscoveryBatch>(limited->batch).proofs.empty());
  check(db.stop_cognition());
  check(db.start_ontology({q},20,5));
  require(get() == expanded);
  check(db.delete_node(middle));
  require(wait_fresh().empty() && !SemanticDeduction::replay(db,initial.front(),now));
  check(OntologyRegistry::publish(db,"one",1,"new",schema));
  await_state(db,State::Failed);
  require(!db.ontology_result());
  check(db.stop_cognition());

  ChallengeRequest challenge;
  challenge.negatives = {{"peer","opposed"}};
  size_t i = 0;
  for (auto scope : {"train","replica","test"}) {
    check(OntologyRegistry::publish(db,scope,0,"fixture",schema));
    ingest(scope,"A","peer","B");
    ingest(scope,"B","peer","A");
    challenge.worlds[i++] = DiscoveryRequest{scope,1,now};
  }
  snap = db.snapshot();
  check(db.start_ontology({challenge},20,5));
  await_state(db,State::Quiescent);
  auto result = db.ontology_result();
  require(result && db.snapshot() == snap);
  auto& candidates = std::get<ChallengeBatch>(result->batch).candidates;
  require(candidates.size() == 1 && candidates[0].verdict == Verdict::Supported);
  check(db.stop_cognition());
  require(!db.ontology_result());
  check(db.close());
  fs::remove_all(path);
}
