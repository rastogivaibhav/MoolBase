#include "ontology_probe_fixture.hpp"
using namespace domains;

int main(int argc,char** argv) {
  require(argc == 2,"fixture required");
  auto root = fs::temp_directory_path() /
      ("probe-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(root),"temporary directory collision");
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  size_t positives = 0, negatives = 0;
  std::optional<Pair> previous;
  for (size_t i = 0; i < 4; ++i) {
    auto path = root/std::to_string(i);
    check(db.open(path,opts));
    ProbeFixture fixture(argv[1],i == 3 ? 2 : i);
    fixture.seed(db);
    const auto& w = fixture.worlds[fixture.target];
    auto& q = fixture.q;
    const auto snap = db.snapshot();
    const auto first = SemanticProbe::evaluate(db,q);
    require(first.state == ProbeState::NeedEvidence && first.question &&
            first.question->premises.size() == 2 && first.positive.empty() &&
            first.negative.empty() && db.snapshot() == snap,"unlabeled release");
    auto asked = fixture.pair(*first.question);
    if (i == 2) previous = asked;
    if (i == 3) require(previous == asked,"probe depends on withheld meaning");
    Links expected = i == 3 ? w.direct : w.truth;
    const bool value = expected.count(asked);
    auto id = fixture.answer(db,first.hypothesis,*first.question,value,"oracle","2026-02-01T00:00:00Z");
    const auto before = db.snapshot();
    auto selected = SemanticProbe::evaluate(db,q);
    require(selected.state == ProbeState::Selected && !selected.question &&
            selected.answer_edges == std::vector<uint32_t>{id} && before == db.snapshot(),
            "selection failed");
    Links scored{asked};
    for (const auto& t : selected.positive) {
      const auto pair = fixture.pair(t);
      require(scored.insert(pair).second && expected.count(pair),"wrong positive or leakage");
      ++positives;
    }
    for (const auto& t : selected.negative) {
      const auto pair = fixture.pair(t);
      require(scored.insert(pair).second && !expected.count(pair),"wrong negative or leakage");
      ++negatives;
    }
    auto hidden = w.truth;
    for (auto p : w.direct) hidden.erase(p);
    require(scored == hidden,"coverage mismatch");
    check(db.close());
    check(db.open(path,opts));
    require(SemanticProbe::replay(db,q,selected),"reopen drift");
    auto forged = selected;
    forged.answer_edges.clear();
    require(!SemanticProbe::replay(db,q,forged),"forgery");
    auto late = q;
    late.answers.as_of = "2027-01-01T00:00:00Z";
    for (auto& world : late.alignment.worlds) world.request.as_of = late.answers.as_of;
    require(SemanticProbe::evaluate(db,late).state == ProbeState::NeedEvidence,"expired evidence");
    auto tiny = q;
    tiny.answers.max_results = 1;
    auto exhausted = SemanticProbe::evaluate(db,tiny);
    require(exhausted.state == ProbeState::Exhausted && exhausted.positive.empty() &&
            exhausted.negative.empty(),"partial results");
    if (i == 0) {
      fixture.answer(db,first.hypothesis,*first.question,!value,"second");
      auto conflict = SemanticProbe::evaluate(db,q);
      require(conflict.state == ProbeState::Inconsistent && conflict.positive.empty() &&
              conflict.negative.empty(),"conflict");
    } else if (i == 1) {
      fixture.answer(db,first.hypothesis,*first.question,value,w.name);
      require(SemanticProbe::evaluate(db,q).state == ProbeState::Invalid,"shared source");
    } else if (i == 2) {
      check(db.delete_node(db.get_edge(id)->from));
      require(SemanticProbe::evaluate(db,q).state == ProbeState::NeedEvidence,"retired answer");
    } else {
      check(OntologyRegistry::publish(db,"labels",1,"replacement",schema));
      require(SemanticProbe::evaluate(db,q).state == ProbeState::Invalid,"revision drift");
    }
    require(!SemanticProbe::replay(db,q,selected),"stale receipt");
    check(db.close());
  }
  require(positives == 120 && negatives == 54,"aggregate mismatch");
  std::cout << "questions=4 positives=" << positives << " negatives=" << negatives << '\n';
  fs::remove_all(root);
}
