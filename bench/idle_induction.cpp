#include "induction_fixture.hpp"
#include <thread>
using namespace induction_test;
using namespace std::chrono_literals;

static InductionBatch idle(Fixture& f) {
  auto snap = f.db.snapshot();
  check(f.db.start_induction(f.q,8,10,5));
  auto deadline = std::chrono::steady_clock::now()+60s;
  while (std::chrono::steady_clock::now() < deadline) {
    if (auto result = f.db.induction_result()) {
      require(result->snapshot == snap && snap == f.db.snapshot());
      require(f.db.cognition_status().cycles == 4);
      check(f.db.stop_cognition());
      require(!f.db.induction_result());
      return *result;
    }
    require(f.db.cognition_status().state != CognitiveBackgroundState::Failed);
    std::this_thread::sleep_for(5ms);
  }
  throw std::runtime_error("idle timeout");
}

int main() {
  for (int seed = 0; seed < 6; ++seed) {
    Fixture f(seed,4);
    const auto snap = f.db.snapshot();
    require(!f.db.induction_result());
    require(!f.db.start_induction(f.q,9,10,5));
    auto result = idle(f);
    require(result.saturated && result.round_sizes == std::vector<size_t>{1,2,3,3});
    require(result.rules.size() == 3 && result.state == DiscoveryState::Complete);
    for (size_t n = 1; n <= 4; ++n) {
      auto sync = induce_rounds(f.db,f.q,n);
      auto expected = std::set<ConditionalLink>(f.gold.begin(),f.gold.begin()+(n < 4 ? n : 3));
      require(sync.predictions == expected && sync.rules == result.rules);
      if (n == 4)
        require(sync.checks == result.checks && sync.predictions == result.predictions);
      std::cout << seed << " round " << n << " correct " << expected.size()
                << " cumulative lookups " << sync.checks << '\n';
    }
    auto limited = f.q;
    limited.evidence.max_results = 1;
    auto exhausted = induce_rounds(f.db,limited,8);
    require(exhausted.state == DiscoveryState::Exhausted && exhausted.predictions.empty());
    require(f.db.snapshot() == snap);
    check(f.db.close());
    check(f.db.open(f.path,f.opts));
    require(!f.db.induction_result());
    auto replay = idle(f);
    require(replay.predictions == result.predictions && replay.premises == result.premises);
    check(OntologyRegistry::publish(f.db,"opaque",1,"fixture",f.schema));
    require(induce_rounds(f.db,f.q,8).state == DiscoveryState::Invalid);
  }
}
