#pragma once
#include "graphene/faiss_index.hpp"
#include <fstream>
#include <omp.h>
#include <sys/resource.h>
#include <thread>

// Exercise actual compaction separately from the 100-row update comparison.
// Using the index API lets us observe publication without a database API change.
template <class Read>
static int churn(Read& read, unsigned d, unsigned n) {
  using namespace std::chrono;
  FaissVectorIndex graph(d);
  FlatVectorIndex exact(d);
  const unsigned removed = std::max(300u, n / 8);
  for (unsigned i = 0; i < n; ++i) {
    auto v = read();
    check(graph.add(i, v));
    if (i >= removed) check(exact.add(i, v));
  }
  std::vector<Vec> added, queries;
  for (int i = 0; i < 100; ++i) added.push_back(read());
  for (int i = 0; i < 5; ++i) read();
  for (int i = 0; i < 200; ++i) queries.push_back(read());
  omp_set_num_threads(4);
  graph.search(queries.front(), k);
  omp_set_num_threads(1);
  auto start = Clock::now();
  for (unsigned i = 0; i < removed; ++i) check(graph.remove(i));
  for (unsigned i = 0; i < added.size(); ++i) {
    check(graph.add(n + i, added[i]));
    check(exact.add(n + i, added[i]));
  }
  auto updated = Clock::now();
  auto visible = [&](const Vec& q) {
    auto hits = graph.search(q, k);
    if (hits.size() != k) throw std::runtime_error("short compaction search");
    for (auto hit : hits)
      if (hit.node_id < removed || hit.node_id >= n + 100) throw std::runtime_error("stale ID");
    return hits;
  };
  unsigned probes = 0;
  while (graph.benchmark_graph_size() >= n || graph.benchmark_buffered()) {
    if (Clock::now() - start > minutes(45)) throw std::runtime_error("compaction timeout");
    visible(queries[probes++ % queries.size()]);
    std::this_thread::sleep_for(milliseconds(20));
  }
  auto published = Clock::now();
  size_t overlap = 0, found = 0;
  for (const auto& q : queries) {
    auto truth = exact.search(q, k);
    for (auto hit : visible(q))
      overlap += std::any_of(truth.begin(), truth.end(), [&](auto r) { return r.node_id == hit.node_id; });
  }
  for (unsigned i = 0; i < added.size(); ++i)
    found += visible(added[i]).front().node_id == n + i;
  std::cout << "removed " << removed << "\nadded 100\nupdate_ms "
            << duration<double, std::milli>(updated - start).count()
            << "\npublished_ms " << duration<double, std::milli>(published - start).count()
            << "\nconcurrent_probes " << probes << "\nslots " << graph.benchmark_graph_size()
            << "\nrecall_at_10 " << double(overlap) / (queries.size() * k)
            << "\nadded_top1 " << found << '\n';
  return 0;
}

// Same layout for both engines: corpus, 100 replacements, 5 warmups, 1000 queries.
static int sweep(std::string engine, const char* file, unsigned d, unsigned n, const char* path) {
  if ((d != dim && d != 100) || (n != 100000 && n != 1000))
    throw std::invalid_argument("invalid sweep dimensions");
  if (engine == "generate") {
    if (d != dim) throw std::invalid_argument("invalid synthetic dimension");
    std::ofstream out(file, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    auto emit = [&](unsigned seed) {
      auto v = unit(seed);
      out.write(reinterpret_cast<const char*>(v.data()), d * sizeof(float));
    };
    for (unsigned i = 0; i < n + 100; ++i) emit(1000000 + i);
    for (int q = -5; q < 1000; ++q) emit(q < 0 ? 1500000 + q : 2000000 + q * 7919);
    out.close();
    return 0;
  }
  std::ifstream in(file, std::ios::binary);
  in.exceptions(std::ios::badbit | std::ios::failbit);
  auto read = [&] {
    Vec v(d);
    in.read(reinterpret_cast<char*>(v.data()), d * sizeof(float));
    return v;
  };
  if (engine == "churn") return churn(read, d, n);
  const int queries = n == 1000 ? 10 : 1000;
  if (engine == "truth") {
    std::vector<Vec> data;
    for (unsigned i = 0; i < n; ++i) data.push_back(read());
    for (int i = 0; i < 105; ++i) read();
    for (int q = 0; q < queries; ++q) {
      std::array<int64_t, k> ids;
      reference(data, read(), ids);
      for (auto id : ids) std::cout << id << ' ';
      std::cout << '\n';
    }
    return 0;
  }
  const bool graph = engine == "hnsw";
  if (!graph && engine != "flat") throw std::invalid_argument("unknown sweep engine");
  DBOptions opt;
  opt.dimension = d;
  opt.vector_index_kind = graph ? VectorIndexKind::Faiss : VectorIndexKind::Flat;
  opt.fsync_on_commit = false;
  GrapheneDB db;
  check(db.open(path, opt));
  auto batch = [&](unsigned first) {
    BatchInput b;
    for (unsigned j = 0; j < 100; ++j) {
      NodeInput node;
      node.content = "vector recall node " + std::to_string(first + j);
      node.vector = read();
      b.nodes.push_back(std::move(node));
      if (first == n) b.delete_node_ids.push_back(j);
    }
    return b;
  };
  auto commit = [&](const BatchInput& b, unsigned first) {
    BatchResult result;
    check(db.put_batch(b, &result));
    if (result.node_ids.size() != 100) throw std::runtime_error("short batch");
    for (unsigned i = 0; i < 100; ++i)
      if (result.node_ids[i] != first + i) throw std::runtime_error("unexpected ID");
  };
  auto elapsed = [](Clock::time_point t) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count();
  };
  auto start = Clock::now();
  for (unsigned i = 0; i < n; i += 100) commit(batch(i), i);
  std::cout << "load " << elapsed(start) << std::endl;
  auto changes = batch(n);
  std::vector<Vec> probes;
  for (int i = 0; i < queries + 5; ++i) probes.push_back(read());
  auto first_search = [&](const char* phase, const Vec& query) {
    benchmark_ef_search = 192;
    omp_set_num_threads(4);
    auto t = Clock::now();
    auto results = db.vector_search(query, k);
    auto ns = elapsed(t);
    if (results.size() != k) throw std::runtime_error("short first search");
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage)) throw std::runtime_error("getrusage");
    std::cout << phase << ' ' << ns << ' ' << usage.ru_maxrss << ' ' << results[0].node_id << std::endl;
    omp_set_num_threads(1);
  };
  first_search("build", probes.front());
  std::string info;
  check(db.inspect(&info));
  if (info.find(graph ? "vector_index=faiss" : "vector_index=flat") == std::string::npos)
    throw std::runtime_error("wrong index");
  for (int ef : {192, 64, 512, 1024, 2048, 4096, 8192, 16384}) {
    benchmark_ef_search = ef;
    const int count = ef == 192 ? queries : std::min(queries, 200);
    for (int q = -5; q < count; ++q) {
      auto t = Clock::now();
      auto hits = db.vector_search(probes[q + 5], k);
      auto ns = elapsed(t);
      if (hits.size() != k) throw std::runtime_error("short search");
      if (q < 0) continue;
      std::cout << "query " << ef << ' ' << ns;
      for (auto hit : hits) std::cout << ' ' << hit.node_id;
      std::cout << '\n';
    }
    std::cout.flush();
    if (!graph || n == 1000) break;
  }
  start = Clock::now();
  commit(changes, n);
  std::cout << "update " << elapsed(start) << std::endl;
  first_search("refresh", changes.nodes.front().vector);
  if (graph && benchmark_trace.merged != SearchTrace::Clock::time_point{}) {
    const auto& t = benchmark_trace;
    auto ns = [](auto dt) { return std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count(); };
    std::cout << "trace " << ns(t.acquired - t.start) << ' ' << ns(t.scanned - t.acquired)
              << ' ' << ns(t.merged - t.scanned) << ' ' << t.buffered << std::endl;
  }
  if (graph) {
    // Measure the immediate query first, then verify steady-state recall
    // only after the worker publishes the 100 new IDs.
    for (;;) {
      check(db.inspect(&info));
      if (info.find("faiss_buffered=0\n") != std::string::npos &&
          info.find("faiss_slots=" + std::to_string(n + 100) + "\n") != std::string::npos) break;
      if (Clock::now() - start > std::chrono::minutes(2)) throw std::runtime_error("integration timeout");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::cout << "published " << elapsed(start) << std::endl;
  }
  unsigned found = 0;
  for (unsigned i = 0; i < 100; ++i) {
    auto hits = db.vector_search(changes.nodes[i].vector, k);
    if (!hits.empty() && hits.front().node_id == n + i) ++found;
    for (auto hit : hits) if (hit.node_id < 100) throw std::runtime_error("stale ID");
  }
  if (db.node_count() != n) throw std::runtime_error("wrong live count");
  std::cout << "found " << found << std::endl;
  for (int q = 0; q < queries; ++q) {
    auto hits = db.vector_search(probes[q + 5], k);
    if (hits.size() != k) throw std::runtime_error("short updated search");
    std::cout << "after";
    for (auto hit : hits) std::cout << ' ' << hit.node_id;
    std::cout << '\n';
  }
  if (graph) {
    // Rotate order to distribute warm-cache effects across all four cases.
    std::vector<long long> timings[4];
    for (int i = 0; i < std::min(64, static_cast<int>(queries)); ++i) {
      for (int j = 0; j < 4; ++j) {
        int mode = (i + j) % 4;
        GraphProbe probe{mode < 2 ? 1 : 4, bool(mode % 2)};
        benchmark_probe = &probe;
        auto hits = db.vector_search(probes[i + 5], k);
        benchmark_probe = nullptr;
        if (hits.size() != k) throw std::runtime_error("short profile search");
        timings[mode].push_back(probe.elapsed.count());
      }
    }
    std::cout << "profile";
    for (auto& samples : timings) {
      std::sort(samples.begin(), samples.end());
      std::cout << ' ' << samples[(samples.size() - 1) / 2];
    }
    std::cout << std::endl;
  }
  // Probe a pure insertion separately, after all fixed-size measurements.
  NodeInput added;
  added.content = "append probe";
  added.vector = random_vec(d, 314159);
  uint32_t appended = 0;
  start = Clock::now();
  check(db.put_node(added, &appended));
  std::cout << "append " << elapsed(start) << '\n';
  start = Clock::now();
  auto nearest = db.vector_search(added.vector, k);
  auto lookup_ns = elapsed(start);
  if (nearest.empty() || nearest.front().node_id != appended)
    throw std::runtime_error("missing append probe");
  std::cout << "lookup " << lookup_ns << '\n';
  check(db.close());
  return 0;
}
