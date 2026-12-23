#include "ontology_domains.hpp"
#include "graphene/ontology_alignment.hpp"

using namespace domains;
using Model = StructuralAlignment;
int main(int argc,char** argv) {
  require(argc == 2,"fixture path required");
  std::ifstream in(argv[1]);
  std::array<World,3> worlds{read(in),read(in),read(in)};
  auto root = fs::temp_directory_path() /
      ("alignment-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(root),"temporary directory collision");
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  GrapheneDB db;
  size_t correct = 0, false_links = 0;
  for (size_t k = 0; k < 3; ++k) {
    auto fold = worlds;
    const auto path = root/std::to_string(k);
    check(db.open(path,opts));
    AlignmentRequest q;
    const std::array<std::string,3> names{"zz","bb","hh"};
    const std::array<std::string,3> decoys{"aa","cc","xx"};
    for (size_t i = 0; i < 3; ++i) {
      auto j = (i+k+1)%3;
      auto& w = fold[j];
      auto name = names[j], decoy = decoys[j];
      q.worlds[i].request = {w.name,1,instant};
      auto declaration = [](std::string relation) {
        return "relation "+relation+" item item direct\n";
      };
      check(OntologyRegistry::publish(db,w.name,0,"fixture","class item\n"+
          declaration(i == 1 ? name : decoy)+declaration(i == 1 ? decoy : name)+
          declaration("cycle")+declaration("deny")));
      if (i == 1) ingest(db,w,{{0,1}},decoy);
      ingest(db,w,i == 2 ? w.direct : w.truth,name);
      if (i != 1) ingest(db,w,{{0,1}},decoy);
      ingest(db,w,{{0,1},{1,2},{2,0}},"cycle");
    }
    auto& target = fold[k];
    const auto snap = db.snapshot();
    auto proposal = Model::propose(db,q);
    require(proposal && db.snapshot() == snap && Model::replay(db,q,*proposal),"missing alignment");
    for (size_t i = 0; i < 3; ++i)
      require(proposal->predicates[i] == names[(i+k+1)%3],"wrong property");
    Links found = target.direct;
    for (const auto& prediction : proposal->predictions)
      require(found.emplace(target.index.at(prediction.from),target.index.at(prediction.to)).second,
              "duplicate prediction");
    require(found == target.truth,"order mismatch");
    correct += proposal->predictions.size();
    std::cout << target.name << " hits=" << proposal->predictions.size() << '\n';
    if (target.name == "locomo") {
      // Same observed data, different withheld semantics. Immediate successor
      // is true only on the direct edges, so every extra pair is false.
      for (auto pair : found) if (!target.direct.count(pair)) ++false_links;
    }
    auto tampered = *proposal;
    tampered.evidence[0].clear();
    require(!Model::replay(db,q,tampered),"altered receipt");
    auto tiny = q;
    tiny.worlds.back().request.max_checks = 1;
    require(!Model::propose(db,tiny),"budget leakage");
    auto duplicate = q;
    duplicate.worlds[1] = duplicate.worlds[0];
    require(!Model::propose(db,duplicate),"duplicate scope");
    check(db.close());
    check(db.open(path,opts));
    require(Model::replay(db,q,*proposal),"reopen drift");
    check(db.close());

    for (int scenario = 0; scenario < 6; ++scenario) {
      const auto copy = root/("case"+std::to_string(k)+"-"+std::to_string(scenario));
      fs::copy(path,copy,fs::copy_options::recursive);
      check(db.open(copy,opts));
      auto request = q;
      auto training = (k+1)%3;
      if (scenario == 0) {
        ingest(db,target,{{1,2}},decoys[k]);  // equally plausible chain
      } else if (scenario == 1) {
        const auto& t = proposal->predictions.front();
        ingest(db,target,{{target.index.at(t.from),target.index.at(t.to)}},"deny");
        request.worlds[2].negatives[names[k]] = "deny";
      } else if (scenario == 2) {
        GenericIngestResult out;
        check(OntologyRegistry::ingest(db,target.name,1,
            {{{"0",decoys[k],"1","item","item",fold[training].name},"0","1"}},&out));
      } else if (scenario == 3) {
        // Introduce a new chain in training with no closing assertion.
        ingest(db,fold[training],{{12,13},{13,14}},names[training]);
      } else if (scenario == 4) {
        auto [a,b] = *target.direct.begin();
        ingest(db,target,{{b,a}},names[k]);
      } else {
        ingest(db,target,{{0,0}},names[k]);
      }
      require(!Model::propose(db,request),"adversarial acceptance");
      check(db.close());
    }
  }
  require(correct == 123 && false_links == 55,"unexpected pooled counts");
  std::cout << "positive hits=" << correct << " successor false=" << false_links << '\n';
  fs::remove_all(root);
}
