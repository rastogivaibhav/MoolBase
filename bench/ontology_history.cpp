#include "graphene/ontology_idle.hpp"

#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace graphene;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {
using Pair = std::pair<size_t,size_t>;
struct Block {
  std::array<std::string,12> names;
  std::set<Pair> parents, truth;
};
void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
void check(Status s) { if (!s) throw std::runtime_error(s.message); }
const std::string instant = "2026-01-01T00:00:00Z";

std::shared_ptr<const OntologyResult> wait_for_result(GrapheneDB& db) {
  auto deadline = std::chrono::steady_clock::now()+60s;
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto result = db.ontology_result()) {
      require(result->state == DiscoveryState::Complete,"incomplete job");
      return result;
    }
    require(db.cognition_status().state != CognitiveBackgroundState::Failed,"worker failure");
    std::this_thread::sleep_for(5ms);
  }
  throw std::runtime_error("worker timeout");
}

GenericIngestResult ingest(GrapheneDB& db,const Block& block,const std::string& scope,
                           const std::string& relation,const std::set<Pair>& links) {
  std::vector<StrictRelationRecord> rows;
  for (auto [i,j] : links) {
    auto& a = block.names[i];
    auto& b = block.names[j];
    rows.push_back({{a,relation,b,"commit","commit",a},a,b});
  }
  GenericIngestResult out;
  check(OntologyRegistry::ingest(db,scope,1,rows,&out));
  return out;
}

void discover(GrapheneDB& db,const fs::path& path,const DBOptions& opts,
              const Block& block,const std::string& scope) {
  check(OntologyRegistry::publish(db,scope,0,"git",
      "class commit\nrelation ancestor commit commit transitive"));
  auto out = ingest(db,block,scope,"ancestor",block.parents);
  std::map<uint32_t,size_t> index;
  for (size_t i = 0; i < block.names.size(); ++i)
    index.emplace(out.entity_nodes.at(block.names[i]),i);
  auto snap = db.snapshot();
  check(db.start_ontology({DiscoveryRequest{scope,1,instant}},20,5));
  auto result = wait_for_result(db);
  const auto& proofs = std::get<DiscoveryBatch>(result->batch).proofs;
  require(!proofs.empty() && db.snapshot() == snap,"missing discoveries or unexpected write");
  std::set<Pair> predictions = block.parents;
  for (const auto& p : proofs) {
    require(p.scope == scope && p.predicate == "ancestor" && p.premises.size() >= 2 &&
            predictions.emplace(index.at(p.subject),index.at(p.object)).second,"unexpected proof");
  }
  require(predictions == block.truth,"Git ancestry mismatch");
  check(db.close());
  check(db.open(path,opts));
  for (const auto& p : proofs)
    require(SemanticDeduction::replay(db,p,instant),"restart drift");
  auto removed = proofs.front().path.at(1);
  check(db.delete_node(removed));
  size_t stale = 0;
  for (const auto& p : proofs) {
    bool affected = false;
    for (auto id : p.path) affected |= id == removed;
    require(SemanticDeduction::replay(db,p,instant) != affected,"retirement mismatch");
    stale += affected;
  }
  require(stale > 0,"no affected receipts");
  std::cout << scope << " pairs=132 direct=" << block.parents.size()
            << " new=" << proofs.size() << " positives=" << predictions.size()
            << " negatives=" << 132-predictions.size() << " invalidated=" << stale << '\n';
}

void challenge(GrapheneDB& db,const std::array<Block,3>& blocks) {
  ChallengeRequest q;
  q.negatives = {{"related","excluded"}};
  for (size_t i = 0; i < blocks.size(); ++i) {
    auto scope = "challenge"+std::to_string(i);
    q.worlds[i] = DiscoveryRequest{scope,1,instant};
    check(OntologyRegistry::publish(db,scope,0,"git",
        "class commit\nrelation related commit commit direct\nrelation excluded commit commit direct"));
    ingest(db,blocks[i],scope,"related",i == 2 ? blocks[i].parents : blocks[i].truth);
  }
  auto score = [&](Verdict expected) {
    auto snap = db.snapshot();
    auto result = wait_for_result(db);
    const auto& candidates = std::get<ChallengeBatch>(result->batch).candidates;
    require(result->snapshot == snap && snap == db.snapshot() && candidates.size() == 1 &&
            candidates.front().property == Property::Transitive &&
            candidates.front().verdict == expected,"challenge mismatch");
    size_t confirmed = 0, opposed = 0;
    const auto& trials = candidates.front().trials.back();
    for (const auto& t : trials) {
      confirmed += t.confirmation.has_value();
      opposed += t.opposition.has_value();
    }
    std::cout << "triggers=" << trials.size() << " confirmed=" << confirmed
              << " opposed=" << opposed << '\n';
  };
  check(db.start_ontology({q},20,5));
  score(Verdict::Unresolved);
  const auto& holdout = blocks.back();
  auto hidden = holdout.truth;
  for (const auto& p : holdout.parents) hidden.erase(p);
  require(!hidden.empty(),"no hidden labels");
  ingest(db,holdout,q.worlds.back().scope,"related",hidden);
  score(Verdict::Supported);
  ingest(db,holdout,q.worlds.back().scope,"excluded",{*hidden.begin()});
  score(Verdict::Refuted);
  check(db.stop_cognition());
}
}  // namespace

int main(int argc,char** argv) {
  require(argc == 2,"fixture path required");
  std::ifstream input(argv[1]);
  std::array<Block,3> blocks;
  std::set<std::string> names;
  for (auto& block : blocks) {
    for (size_t i = 0; i < block.names.size(); ++i) {
      std::string direct,truth;
      input >> block.names[i] >> direct >> truth;
      require(input && block.names[i].size() == 40 && names.insert(block.names[i]).second &&
              direct.size() == 12 && truth.size() == 12 &&
              (direct+truth).find_first_not_of("01") == std::string::npos,"invalid fixture");
      for (size_t j = 0; j < 12; ++j) {
        if (direct[j] == '1') block.parents.emplace(i,j);
        if (truth[j] == '1') block.truth.emplace(i,j);
      }
    }
  }
  std::string extra;
  require(!(input >> extra),"trailing evidence");
  auto path = fs::temp_directory_path() /
      ("history-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(path),"temporary directory collision");
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  check(db.open(path,opts));
  for (size_t i = 0; i < blocks.size(); ++i)
    discover(db,path,opts,blocks[i],"block"+std::to_string(i));
  check(db.close());
  check(db.open(path/"challenge",opts));
  challenge(db,blocks);
  check(db.close());
  fs::remove_all(path);
}
