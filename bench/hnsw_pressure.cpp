// Direct-index stress probe. Run beside real/data from the GloVe sweep.
// With 40000 or 100000, use the first 60K GloVe rows as the seed and
// append the requested number of distinct rows from a longer training file.
#include "graphene/faiss_index.hpp"

#include <atomic>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace graphene;
using Clock = std::chrono::steady_clock;

static void check(bool ok) {
  if (!ok) throw std::runtime_error("HNSW pressure invariant failed");
}

int main(int argc, char** argv) {
  const unsigned burst = argc > 1 ? std::stoul(argv[1]) : 20000;
  check(burst == 20000 || burst == 40000 || burst == 100000);
  const unsigned seed = burst == 20000 ? 80000 : 60000;
  const unsigned total = seed + burst;
  std::ifstream f(argc > 2 ? argv[2] : "real/data", std::ios::binary);
  FaissVectorIndex index(100);
  auto next = [&](unsigned i) {
    Node n;
    n.id = i;
    n.vector.resize(100);
    check(bool(f.read(reinterpret_cast<char*>(n.vector.data()), n.vector.size() * sizeof(float))));
    return n;
  };
  for (unsigned i = 0; i < seed; ++i) check(bool(index.add(i, next(i).vector)));
  std::vector<std::vector<Node>> batches(burst / 100);
  for (unsigned i = 0; i < burst; ++i) batches[i / 100].push_back(next(seed + i));
  auto q = batches.front()[0].vector;
  omp_set_num_threads(4);
  check(index.search(q, 10).size() == 10);
  omp_set_num_threads(1);
  // Owned exclusively by the reader until join. Include the final drain.
  std::vector<double> reads, merges;
  reads.reserve(16384);
  merges.reserve(16384);
  std::jthread reader([&](std::stop_token stop) {
    omp_set_num_threads(1);
    while (!stop.stop_requested()) {
      const auto start = Clock::now();
      auto hits = index.search(q, 10);
      reads.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
      auto& trace = benchmark_trace;
      if (trace.buffered >= 12000 && trace.merged > trace.scanned)
        merges.push_back(std::chrono::duration<double, std::milli>(trace.merged - trace.scanned).count());
      check(hits.size() == 10);
      std::unordered_set<unsigned> seen;
      for (auto& r : hits) check(r.node_id < total && seen.insert(r.node_id).second);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
  });

  std::vector<double> ms;
  size_t peak = 0;
  auto begin = Clock::now();
  for (auto& b : batches) {
    auto start = Clock::now();
    check(bool(index.add_batch(b)));
    ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    if (ms.back() > 10)
      std::cout << "batch=" << ms.size() << " ms=" << ms.back()
                << " room_ms=" << benchmark_wait.count() / 1e6 << std::endl;
    peak = std::max(peak, index.benchmark_buffered());
    check(peak <= 6 * 4096);
    check(index.search(b.back().vector, 1).at(0).node_id == b.back().id);
  }
  auto ack = Clock::now();
  while (index.benchmark_buffered() || index.benchmark_graph_size() != total) {
    if (Clock::now() - begin > std::chrono::minutes(10)) return 2;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  auto end = Clock::now();
  reader.request_stop();
  reader.join();
  std::sort(ms.begin(), ms.end());
  auto report = [](const char* label, std::vector<double>& samples) {
    std::sort(samples.begin(), samples.end());
    if (samples.empty()) return;
    const size_t last = samples.size() - 1;
    std::cout << label << "_samples=" << samples.size() << " p50=" << samples[last / 2]
              << " p95=" << samples[last * 95 / 100] << " max=" << samples.back() << '\n';
  };
  report("read_ms", reads);
  report("merge_ms_12k_plus", merges);
  std::cout << "reads=" << reads.size() << " peak=" << peak << " p50=" << ms[ms.size() / 2 - 1]
            << " p95=" << ms[ms.size() * 95 / 100 - 1] << " max=" << ms.back()
            << " over100ms=" << std::count_if(ms.begin(), ms.end(), [](double t) { return t > 100; })
            << " over10ms=" << std::count_if(ms.begin(), ms.end(), [](double t) { return t > 10; })
            << " ack_s=" << std::chrono::duration<double>(ack - begin).count()
            << " drain_s=" << std::chrono::duration<double>(end - ack).count() << std::endl;
}
