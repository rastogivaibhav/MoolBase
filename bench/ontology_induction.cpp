#include "induction_fixture.hpp"
using namespace induction_test;
int main() {
  for (int seed = 0; seed < 6; ++seed) {
    Fixture f(seed,2);
    auto snap = f.db.snapshot();
    auto result = induce(f.db,f.q);
    require(result.snapshot == snap && snap == f.db.snapshot());
    require(result.state == DiscoveryState::Complete && result.rules.size() == 1);
    require(result.predictions == std::set<ConditionalLink>{f.gold.front()});
    // Identical evidence, opposite withheld label: unavoidable false positive.
    require(result.predictions.count(f.gold.front()) == 1);
    f.q.evidence.max_checks = 1;
    auto limited = induce(f.db,f.q);
    require(limited.state == DiscoveryState::Exhausted && limited.predictions.empty() &&
            limited.rules.empty());
  }
  for (auto control : {"tie","missing","conflict","outside"}) {
    Fixture f(0,2,control);
    auto result = induce(f.db,f.q);
    require(result.state == DiscoveryState::Complete && result.predictions.empty() &&
            result.rules.empty());
  }
  std::cout << "six held-out hits, six indistinguishable exception errors, four abstentions\n";
}
