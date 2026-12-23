#include "ontology_probe_fixture.hpp"

using namespace domains;
using namespace std::chrono_literals;

static std::shared_ptr<const ProbeResult> next(GrapheneDB& db) {
  auto deadline = std::chrono::steady_clock::now()+60s;
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto result = db.probe_result()) return result;
    require(db.cognition_status().state != CognitiveBackgroundState::Failed,"probe worker failure");
    std::this_thread::sleep_for(5ms);
  }
  throw std::runtime_error("probe timeout");
}

int main(int argc,char** argv) {
  require(argc == 2,"fixture required");
  auto root = fs::temp_directory_path() /
      ("adaptive-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(root),"temporary directory collision");
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  size_t questions = 0, positives = 0, negatives = 0;
  for (size_t cutoff = 1; cutoff <= 11; ++cutoff) {
    auto path = root/std::to_string(cutoff);
    check(db.open(path,opts));
    ProbeFixture fixture(argv[1],2);
    fixture.seed(db);
    AdaptiveRequest q{fixture.q,4};
    auto truth = [&](const Trial& t) {
      // Independent oracle: chronological session IDs, not inferred distances.
      auto [later,earlier] = fixture.pair(t);
      require(later > earlier && later-earlier >= 2,"invalid order");
      return later-earlier <= cutoff;
    };
    auto initial = db.snapshot();
    require(!db.start_probes({fixture.q,0}),"zero question budget");
    check(db.start_probes(q,20,5));
    require(!db.start_cognition() && !db.ontology_result(),"concurrent worker");
    auto result = next(db);
    require(result->cutoffs.size() == 11 && db.snapshot() == initial,"initial model set");
    if (cutoff == 1) {
      auto cycles = db.cognition_status().cycles;
      std::this_thread::sleep_for(100ms);
      require(db.cognition_status().cycles == cycles,"worker did not park");
    }
    Links asked;
    auto last_write = initial;
    while (result->state == ProbeState::NeedEvidence) {
      require(result->question && result->positive.empty() && result->negative.empty(),
              "premature answer");
      auto t = *result->question;
      require(asked.insert(fixture.pair(t)).second && asked.size() <= 4,"query budget");
      auto count = result->cutoffs.size();
      fixture.answer(db,result->hypothesis,t,truth(t));
      last_write = db.snapshot();
      auto cached = db.probe_result();
      require(!cached || cached->snapshot == db.snapshot(),"stale worker result");
      result = next(db);
      require(result->cutoffs.size() <= (count+1)/2,"unbalanced split");
      if (asked.size() == 1 && cutoff == 1) {
        check(db.stop_cognition());
        check(db.start_probes({fixture.q,1},20,5));
        auto limited = next(db);
        require(limited->state == ProbeState::Exhausted && !limited->question &&
                limited->positive.empty() && limited->negative.empty(),"budget leakage");
        check(db.close());
        check(db.open(path,opts));
        require(!db.probe_result(),"worker auto-started");
        check(db.start_probes(q,20,5));
        require(*next(db) == *result,"restart drift");
      }
    }
    require(result->state == ProbeState::Selected && result->cutoffs == std::vector<size_t>{cutoff}
            && result->answer_edges.size() == asked.size() && AdaptiveProbe::replay(db,q,*result),
            "wrong selection");
    require(db.snapshot() == last_write,"worker wrote to store");
    auto scored = asked;
    for (const auto& t : result->positive) {
      require(scored.insert(fixture.pair(t)).second && truth(t),"wrong positive");
      ++positives;
    }
    for (const auto& t : result->negative) {
      require(scored.insert(fixture.pair(t)).second && !truth(t),"wrong negative");
      ++negatives;
    }
    require(scored.size() == 55,"incomplete scoring");
    questions += asked.size();
    std::cout << "cutoff=" << cutoff << " questions=" << asked.size() << '\n';
    if (cutoff == 2) {
      // Same answers so far, but one unqueried distance-two pair is false.
      // The selected model necessarily made that one false prediction.
      auto exception = result->positive.at(0);
      require(exception.premises.size() == 2 && !asked.count(fixture.pair(exception)),
              "exception must be hidden");
      fixture.answer(db,result->hypothesis,exception,false,"counterexample");
      auto rejected = next(db);
      require(rejected->state == ProbeState::Inconsistent && rejected->positive.empty() &&
              rejected->negative.empty() && !AdaptiveProbe::replay(db,q,*result),
              "counterexample ignored");
      std::cout << "exception false=1 before reveal, abstained after reveal\n";
    }
    check(db.stop_cognition());
    require(!db.probe_result(),"stopped result");
    check(db.close());
  }
  require(questions+positives+negatives == 605,"aggregate mismatch");
  std::cout << "questions=" << questions << " positives=" << positives
            << " negatives=" << negatives << '\n';
  fs::remove_all(root);
}
