#include "induction_fixture.hpp"
#include <algorithm>
#include <barrier>
#include <thread>

using namespace induction_test;
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;

static double micros(Time a,Time b) {
  return std::chrono::duration<double,std::micro>(b-a).count();
}

struct Read {
  Time end{};
  double us{};
  uint64_t before{}, after{}, snapshot{};
  std::string actions;
};

static double percentile(std::vector<double> data,size_t p) {
  require(!data.empty());
  std::sort(data.begin(),data.end());
  return data[(data.size()*p+99)/100-1];
}

int main(int argc,char** argv) {
  require(argc == 2);
  size_t clients,burst,changes;
  std::string mode,key;
  require(bool(std::cin >> mode >> clients >> burst >> changes >> key));
  require(clients && clients <= 8 && burst && burst <= 8 && changes && changes <= 32 &&
          changes%2 == 0 && (mode == "fresh" || mode == "reuse"));
  std::vector<std::string> names(26);
  for (auto& name : names) require(bool(std::cin >> name));
  std::vector<StrictRelationRecord> rows,restore;
  std::string x,r,y,source,from,until;
  while (std::cin >> x >> r >> y >> source >> from >> until) {
    GenericRelationRecord f{x,r,y,"item","item",source};
    if (from != "-") f.valid_from = from;
    if (until != "-") f.valid_until = until;
    rows.push_back({f,x,y});
    if (x == key || y == key) restore.push_back(rows.back());
  }
  require(rows.size() == 98 && restore.size() == 3);
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  check(db.open(argv[1],opts));
  check(OntologyRegistry::publish(db,"mixed",0,"fixture",
        "class item\nrelation p4 item item direct\nrelation p9 item item direct\n"
        "relation p2 item item direct\nrelation p7 item item direct"));
  GenericIngestResult out;
  check(OntologyRegistry::ingest(db,"mixed",1,rows,&out));
  std::vector<uint32_t> jobs;
  for (const auto& name : names) jobs.push_back(out.entity_nodes.at(name));
  auto node = out.entity_nodes.at(key);
  const InductionRequest q{{"mixed",1,"2013-07-01T00:00:00Z"},{{"p2","p7"}}};
  const Corroboration policy{"p9","teams","games"};
  auto read = [&]() {
    Read t;
    auto begin = Clock::now();
    t.before = db.snapshot();
    auto result = mode == "reuse" ? db.reuse_corroborated(q,policy) :
        std::make_shared<const InductionBatch>(induce_corroborated(db,q,policy));
    if (result && result->state == DiscoveryState::Complete) {
      t.snapshot = result->snapshot;
      std::map<uint32_t,uint32_t> values;
      for (auto& [p,a,b] : result->predictions)
        require(p == "p2" && values.emplace(a,b).second);
      for (size_t i = 0; i < jobs.size(); ++i) {
        for (size_t j = i+1; j < jobs.size(); ++j) {
          auto a = values.find(jobs[i]), b = values.find(jobs[j]);
          t.actions.push_back(a == values.end() || b == values.end() ? 'D' :
                              a->second == b->second ? 'C' : 'S');
        }
      }
    } else {
      require(!result || result->state == DiscoveryState::Invalid);
    }
    t.after = db.snapshot();
    t.end = Clock::now();
    t.us = micros(begin,t.end);
    return t;
  };
  const auto full = read().actions;
  require(full.size() == 325 && full.find('D') == std::string::npos);
  auto retired = full;
  retired.replace(0,25,25,'D'); // First job loses its lookup path.
  std::vector<uint64_t> versions{db.snapshot()};
  std::vector<Time> commits(changes);
  std::vector<double> writes;
  std::vector<std::vector<Read>> samples(clients,std::vector<Read>(changes*(burst+1)));
  std::barrier<> phase(static_cast<std::ptrdiff_t>(clients+1));
  std::vector<std::thread> readers;
  for (size_t i = 0; i < clients; ++i) {
    readers.emplace_back([&,i]() {
      for (size_t k = 0; k < changes; ++k) {
        auto base = k*(burst+1);
        phase.arrive_and_wait();
        for (size_t n = 0; n < burst; ++n) samples[i][base+n] = read();
        phase.arrive_and_wait();
        samples[i][base+burst] = read();
        phase.arrive_and_wait();
      }
    });
  }
  const auto start = Clock::now();
  for (size_t k = 0; k < changes; ++k) {
    phase.arrive_and_wait();
    const auto begin = Clock::now();
    if (k%2 == 0) check(db.delete_node(node));
    else {
      GenericIngestResult fresh;
      check(OntologyRegistry::ingest(db,"mixed",1,restore,&fresh));
      node = fresh.entity_nodes.at(key);
    }
    commits[k] = Clock::now();
    writes.push_back(micros(begin,commits[k]));
    versions.push_back(db.snapshot());
    phase.arrive_and_wait();
    phase.arrive_and_wait();
  }
  for (auto& reader : readers) reader.join();
  const auto seconds = std::chrono::duration<double>(Clock::now()-start).count();
  std::vector<double> latency,lag;
  size_t misses = 0, deferred = 0, overlaps = 0;
  for (size_t k = 0; k < changes; ++k) {
    auto earliest = Time::max();
    require(versions[k] < versions[k+1]);
    for (const auto& series : samples) {
      for (size_t n = 0; n <= burst; ++n) {
        const auto& t = series[k*(burst+1)+n];
        latency.push_back(t.us);
        if (n == burst) {
          earliest = std::min(earliest,t.end);
          require(t.snapshot == versions[k+1]);
        }
        if (t.before != t.after) ++overlaps;
        if (t.actions.empty()) {
          require(t.before != t.after && n != burst);
          ++misses;
          continue;
        }
        require(t.snapshot >= t.before && t.snapshot <= t.after);
        const bool old = t.snapshot == versions[k];
        require(old || t.snapshot == versions[k+1]);
        const bool missing = (old ? k : k+1)%2 != 0;
        require(t.actions == (missing ? retired : full));
        if (missing) deferred += 25;
      }
    }
    lag.push_back(micros(commits[k],earliest));
  }
  check(db.close());
  check(db.open(argv[1],opts));
  require(read().actions == full);
  check(db.close());
  std::cout << full << '\n' << retired << '\n' << latency.size() << ' ' << misses << ' '
            << overlaps << ' ' << deferred << ' ' << (latency.size()-misses)/seconds;
  for (auto series : {latency,writes,lag})
    for (size_t p : {50,95,99}) std::cout << ' ' << percentile(series,p);
  std::cout << '\n';
}
