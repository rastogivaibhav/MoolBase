#include "induction_fixture.hpp"
#include <algorithm>
using namespace induction_test;

int main(int argc,char** argv) {
  const bool paired = argc == 3 && std::string(argv[2]) == "--paired";
  const bool dated = paired || (argc == 3 && std::string(argv[2]) == "--dated");
  require(argc == 2 || dated);
  std::string target,no,x,r,y;
  require(bool(std::cin >> target >> no));
  std::string lookup, as_of = "2026-01-01T00:00:00Z";
  if (dated) require(bool(std::cin >> lookup >> as_of));
  std::vector<StrictRelationRecord> rows;
  std::set<std::string> names;
  while (std::cin >> x >> r >> y) {
    require(rows.size() < 256);
    names.insert(r);
    GenericRelationRecord record{x,r,y,"item","item","tables"};
    if (paired) require(bool(std::cin >> record.source_id));
    if (dated) {
      std::string from,until;
      require(bool(std::cin >> from >> until));
      if (from != "-") record.valid_from = from;
      if (until != "-") record.valid_until = until;
    }
    rows.push_back({record,x,y});
  }
  require(std::cin.eof());
  std::string schema = "class item";
  for (const auto& name : names) schema += "\nrelation "+name+" item item direct";
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  check(db.open(argv[1],opts));
  check(OntologyRegistry::publish(db,"tables",0,"fixture",schema));
  GenericIngestResult out;
  check(OntologyRegistry::ingest(db,"tables",1,rows,&out));
  std::map<uint32_t,std::string> ids;
  for (const auto& [key,id] : out.entity_nodes) ids.emplace(id,key);
  require(ids.size() == out.entity_nodes.size());
  InductionRequest q{{"tables",1,as_of},{{target,no}}};
  const auto snap = db.snapshot();
  Corroboration policy{lookup,"teams","games"};
  auto evaluate = [&] {
    if (paired) return induce_corroborated(db,q,policy);
    return dated ? induce_dated(db,q,lookup) : induce(db,q);
  };
  auto warm = evaluate();
  require(warm.state == DiscoveryState::Complete && (dated || warm.premises.size() == rows.size()));
  if (paired) {
    auto dated_only = db.reuse_induction(q,lookup);
    auto cached = db.reuse_corroborated(q,policy);
    require(cached && cached != dated_only && cached == db.reuse_corroborated(q,policy) &&
            cached->predictions == warm.predictions && cached->premises == warm.premises);
    auto invalid = db.reuse_corroborated(q,{lookup,"teams","teams"});
    require(invalid && invalid->state == DiscoveryState::Invalid);
    auto absent = db.reuse_corroborated(q,{lookup,"teams","absent"});
    require(absent && absent != cached && absent->predictions.empty());
    std::map<uint32_t,std::set<std::string>> sources;
    for (auto id : warm.premises) {
      auto edge = db.get_edge(id,snap).value();
      if (edge.metadata.at("relation_id") == lookup)
        sources[edge.from].insert(edge.metadata.at("source_id"));
    }
    for (const auto& entry : sources)
      require(entry.second == std::set<std::string>{"teams","games"});
    require(warm.predictions.empty() || !sources.empty());
  }
  std::vector<int64_t> times;
  using namespace std::chrono;
  for (int i = 0; i < 5; ++i) {
    auto start = steady_clock::now();
    auto run = evaluate();
    times.push_back(duration_cast<nanoseconds>(steady_clock::now()-start).count());
    require(run.state == DiscoveryState::Complete && run.snapshot == snap &&
            run.predictions == warm.predictions && run.rules == warm.rules);
  }
  require(db.snapshot() == snap);
  std::sort(times.begin(),times.end());
  std::cout << warm.checks << ' ' << times[2] << '\n';
  for (const auto& [predicate,a,b] : warm.predictions) {
    require(predicate == target);
    std::cout << ids.at(a) << ' ' << ids.at(b) << '\n';
  }
  check(db.close());
}
