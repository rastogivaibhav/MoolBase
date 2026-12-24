#include "induction_fixture.hpp"
#include <algorithm>
#include <barrier>
#include <ctime>
#include <thread>
#ifdef __linux__
#include <fstream>
#endif

using namespace induction_test;
using Clock = std::chrono::steady_clock;
using Queues = std::map<uint32_t,uint32_t>;

static std::string dispatch(const Queues& queues,const std::vector<uint32_t>& jobs) {
  std::vector<uint32_t> values;
  for (auto id : jobs) values.push_back(queues.at(id));
  std::string actions;
  actions.reserve(jobs.size()*(jobs.size()-1)/2);
  for (size_t i = 0; i < values.size(); ++i)
    for (size_t j = i+1; j < values.size(); ++j)
      actions.push_back(values[i] == values[j] ? 'C' : 'S');
  return actions;
}

static double thread_seconds() {
#ifdef __linux__
  timespec ts{};
  require(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&ts) == 0);
  return double(ts.tv_sec) + double(ts.tv_nsec)*1e-9;
#else
  return 0;
#endif
}

int main(int argc,char** argv) {
  require(argc == 2);
  size_t clients,requests,count;
  std::string mode;
  require(bool(std::cin >> mode >> clients >> requests >> count));
  require((mode == "cached" || mode == "fresh" || mode == "reuse") && clients && clients <= 8 &&
          requests && requests <= 128 && requests % clients == 0 && count >= 2 && count <= 125);
  std::vector<std::string> subjects(count);
  for (auto& id : subjects) require(bool(std::cin >> id));
  std::vector<StrictRelationRecord> rows;
  std::string x,r,y;
  while (std::cin >> x >> r >> y) {
    require(rows.size() < 257);
    rows.push_back({{x,r,y,"item","item","tables"},x,y});
  }
  require(std::cin.eof());
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  check(db.open(argv[1],opts));
  check(OntologyRegistry::publish(db,"tables",0,"fixture",
      "class item\nrelation p4 item item direct\nrelation p9 item item direct\n"
      "relation p2 item item direct\nrelation p7 item item direct"));
  GenericIngestResult out;
  // Two legal ingests for the over-limit control. Never lift the batch cap.
  if (rows.size() == 257) {
    GenericIngestResult extra;
    check(OntologyRegistry::ingest(db,"tables",1,{rows.back()},&extra));
    rows.pop_back();
  }
  check(OntologyRegistry::ingest(db,"tables",1,rows,&out));
  check(db.close());
  check(db.open(argv[1],opts));
  const auto snap = db.snapshot();
  InductionRequest q{{"tables",1,"2026-01-01T00:00:00Z"},{{"p2","p7"}}};
  if (count == 125) {
    auto result = induce(db,q);
    auto refused = db.reuse_induction(q);
    require(refused && refused->state == DiscoveryState::Exhausted &&
            refused->predictions.empty() && refused != db.reuse_induction(q));
    require(result.state == DiscoveryState::Exhausted && result.predictions.empty() &&
            result.rules.empty() && db.edge_count() == 257);
    check(db.close());
    std::cout << "exhausted\n";
    return 0;
  }
  std::vector<uint32_t> jobs;
  for (const auto& id : subjects) jobs.push_back(out.entity_nodes.at(id));
  auto assignments = [&](const InductionBatch& result) {
    require(result.state == DiscoveryState::Complete && result.snapshot == snap);
    Queues queues;
    for (const auto& [p,a,b] : result.predictions)
      require(p == "p2" && queues.emplace(a,b).second);
    require(queues.size() == count);
    return queues;
  };
  const auto cached = assignments(induce(db,q));
  const auto expected = dispatch(cached,jobs);
  auto request = [&]() {
    require(db.snapshot() == snap);
    if (mode == "reuse") {
      auto result = db.reuse_induction(q);
      require(bool(result));
      return dispatch(assignments(*result),jobs);
    }
    return mode == "cached" ? dispatch(cached,jobs) : dispatch(assignments(induce(db,q)),jobs);
  };
  std::vector<double> us(requests), cpu(clients);
  std::vector<std::string> answers(requests);
  std::vector<std::thread> readers;
  std::barrier<> ready(static_cast<std::ptrdiff_t>(clients+1));
  std::barrier<> start(static_cast<std::ptrdiff_t>(clients+1));
  for (size_t t = 0; t < clients; ++t) {
    readers.emplace_back([&,t]() {
      require(request() == expected);
      ready.arrive_and_wait();
      start.arrive_and_wait();
      const auto begin_cpu = thread_seconds();
      for (size_t i = t; i < requests; i += clients) {
        auto begin = Clock::now();
        answers[i] = request();
        us[i] = std::chrono::duration<double,std::micro>(Clock::now()-begin).count();
      }
      cpu[t] = thread_seconds()-begin_cpu;
    });
  }
  ready.arrive_and_wait();
  auto wall = Clock::now();
  start.arrive_and_wait();
  for (auto& reader : readers) reader.join();
  double seconds = std::chrono::duration<double>(Clock::now()-wall).count();
  double cpu_seconds = 0;
  for (auto elapsed : cpu) cpu_seconds += elapsed;
  for (const auto& answer : answers) require(answer == expected);
  require(db.snapshot() == snap);
  check(db.close());
  long rss = 0;
#ifdef __linux__
  std::ifstream status("/proc/self/status");
  for (std::string line; std::getline(status,line);)
    if (line.starts_with("VmHWM:")) rss = std::stol(line.substr(6));
#endif
  std::sort(us.begin(),us.end());
  auto percentile = [&](size_t p) { return us[(requests*p+99)/100-1]; };
  std::cout << expected << '\n' << requests/seconds << ' ' << percentile(50) << ' '
            << percentile(95) << ' ' << percentile(99) << ' ' << cpu_seconds/requests
            << ' ' << rss << '\n';
}
