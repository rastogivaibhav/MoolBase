#include "induction_fixture.hpp"
#include <barrier>
#include <thread>
using namespace induction_test;

int main() {
  Fixture f(0,2,"dated");
  auto& db = f.db;
  auto& q = f.q;
  const std::string lookup = "r7";
  auto first = db.reuse_induction(q,lookup);
  require(first && first->predictions == std::set<ConditionalLink>{f.gold.front()});
  require(first == db.reuse_induction(q,lookup));
  auto plain = db.reuse_induction(q);
  require(plain && plain != first && plain->predictions == first->predictions);
  auto miss = db.reuse_induction(q,lookup);
  require(miss && miss != first && miss != plain);
  auto expired = q;
  expired.evidence.as_of = "2026-01-01T00:00:01Z";
  auto late = db.reuse_induction(expired,lookup);
  require(late && late->state == DiscoveryState::Complete && late->predictions.empty());
  for (int i = 0; i < 6; ++i) {
    auto base = db.reuse_induction(q,lookup);
    auto changed = q;
    switch (i) {
      case 0: changed.evidence.max_slots = 1; break;
      case 1: changed.evidence.max_checks = 1; break;
      case 2: changed.evidence.max_results = 0; break;
      case 3: changed.evidence.scope = "other"; break;
      case 4: changed.evidence.revision = 2; break;
      case 5: changed.targets.clear(); break;
    }
    auto fail = db.reuse_induction(changed,lookup);
    require(fail && fail->state != DiscoveryState::Complete &&
            fail != db.reuse_induction(changed,lookup));
    require(base == db.reuse_induction(q,lookup));
  }
  auto invalid = db.reuse_induction(q,"");
  require(invalid && invalid->state == DiscoveryState::Invalid);
  auto before = db.reuse_induction(q,lookup);
  check(db.close());
  require(!db.reuse_induction(q,lookup));
  check(db.open(f.path,f.opts));
  auto reopened = db.reuse_induction(q,lookup);
  require(reopened && reopened != before && reopened->predictions == before->predictions);

  // A concurrent call may linearize before retirement, after it, or miss on contention.
  std::barrier<> phase(5);
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back([&] {
      phase.arrive_and_wait();
      for (int j = 0; j < 64; ++j) {
        auto batch = db.reuse_induction(q,lookup);
        if (!batch) continue;
        require(batch->state == DiscoveryState::Complete);
        if (batch->snapshot == reopened->snapshot)
          require(batch->predictions == reopened->predictions);
        else
          require(batch->snapshot > reopened->snapshot && batch->predictions.empty());
      }
      phase.arrive_and_wait();
      auto after = db.reuse_induction(q,lookup);
      require(after && after->snapshot == db.snapshot() && after->predictions.empty());
    });
  }
  phase.arrive_and_wait();
  check(db.delete_node(std::get<2>(f.gold.front())));
  phase.arrive_and_wait();
  for (auto& t : readers) t.join();

  GenericRelationRecord row{"n21",lookup,"replacement","item","item","fixture"};
  row.valid_from = "2025-01-01T00:00:00Z";
  row.valid_until = "2027-01-01T00:00:00Z";
  GenericIngestResult out;
  check(OntologyRegistry::ingest(db,"opaque",1,{{row,"n21","replacement"}},&out));
  auto refreshed = db.reuse_induction(q,lookup);
  require(refreshed && refreshed->predictions == induce_dated(db,q,lookup).predictions &&
          refreshed->predictions.size() == 1 &&
          std::get<2>(*refreshed->predictions.begin()) == out.entity_nodes.at("replacement"));
  check(OntologyRegistry::publish(db,"opaque",1,"fixture",f.schema));
  auto stale = db.reuse_induction(q,lookup);
  require(stale && stale->state == DiscoveryState::Invalid);
  q.evidence.revision = 2;
  auto next = db.reuse_induction(q,lookup);
  require(next && next->state == DiscoveryState::Complete && next->predictions.empty());
}
