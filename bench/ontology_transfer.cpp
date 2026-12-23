#include "ontology_domains.hpp"

using namespace domains;
int main(int argc,char** argv) {
  require(argc == 2,"fixture required");
  std::ifstream in(argv[1]);
  std::array<World,3> worlds{read(in),read(in),read(in)};
  auto root = fs::temp_directory_path() /
      ("transfer-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(root),"temp collision");
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  GrapheneDB db;
  check(db.open(root/"declared",opts));
  for (auto w : worlds) {
    check(OntologyRegistry::publish(db,w.name,0,"fixture",
          "class item\nrelation r item item transitive"));
    ingest(db,w,w.direct);
    auto snapshot = db.snapshot();
    check(db.start_ontology({DiscoveryRequest{w.name,1,instant}},20,5));
    auto result = wait(db);
    auto& proofs = std::get<DiscoveryBatch>(result->batch).proofs;
    Links predicted = w.direct;
    for (auto& p : proofs)
      require(p.premises.size() >= 2 && predicted.emplace(w.index.at(p.subject),
              w.index.at(p.object)).second,"duplicate or trivial proof");
    require(predicted == w.truth && snapshot == db.snapshot(),"closure mismatch");
    std::cout << w.name << " direct=" << w.direct.size() << " new=" << proofs.size()
              << " positives=" << predicted.size() << " negatives=" << 132-predicted.size() << '\n';
    check(db.stop_cognition());
  }
  check(db.close());

  for (size_t k = 0; k < 3; ++k) {
    check(db.open(root/std::to_string(k),opts));
    auto fold = worlds;
    ChallengeRequest q;
    q.negatives = {{"r","no"}};
    for (size_t i = 0; i < 3; ++i) {
      auto& w = fold[(k+i+1)%3];
      q.worlds[i] = {w.name,1,instant};
      check(OntologyRegistry::publish(db,w.name,0,"fixture",schema));
      ingest(db,w,i == 2 ? w.direct : w.truth);
    }
    auto& held = fold[k];
    auto snap = db.snapshot();
    check(db.start_ontology({q},20,5));
    auto result = wait(db);
    const auto& candidates = std::get<ChallengeBatch>(result->batch).candidates;
    require(candidates.size() == 1 && snap == db.snapshot(),"unexpected candidates or writes");
    auto blind = predictions(held,candidates.front());
    std::cout << held.name << " blind=" << blind.size() << " hidden="
              << held.truth.size()-held.direct.size() << '\n';
    ingest(db,held,{*blind.begin()},"no");
    auto opposed = wait(db);
    const auto& challenged = std::get<ChallengeBatch>(opposed->batch).candidates;
    require(challenged.size() == 1 && challenged.front().verdict == Verdict::Refuted,"not refuted");
    check(db.close());
  }
  fs::remove_all(root);
}
