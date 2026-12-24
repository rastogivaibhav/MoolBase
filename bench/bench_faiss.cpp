#include "graphene/db.hpp"
#include "recall_vectors.hpp"
#ifdef GRAPHENEDB_QDRANT_DRIVER
#include <charconv>
#else
#include <faiss/IndexFlat.h>
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace graphene;
using Clock = std::chrono::steady_clock;
constexpr unsigned dim = 384, k = 10;
using Vec = std::vector<float>;

static double norm(const Vec& v) {
  double sum = 0;
  for (float x : v) sum += double(x) * x;
  return std::sqrt(sum);
}

static Vec unit(unsigned seed) {
  auto v = random_vec(dim, seed);
  double length = norm(v);
  for (auto& x : v) x = float(x / length);
  return v;
}

static void check(Status st) {
  if (!st) throw std::runtime_error(st.message);
}

// Separate process, exhaustive double-precision cosine with ID tie break.
static void reference(const std::vector<Vec>& data, const Vec& query,
                      std::array<int64_t, k>& ids) {
  std::vector<std::pair<double, unsigned>> scores;
  scores.reserve(data.size());
  const double length = norm(query);
  for (unsigned i = 0; i < data.size(); ++i) {
    double dot = 0;
    for (size_t j = 0; j < query.size(); ++j) dot += double(data[i][j]) * query[j];
    scores.emplace_back(-dot / (norm(data[i]) * length), i);
  }
  std::partial_sort(scores.begin(), scores.begin() + k, scores.end());
  for (unsigned i = 0; i < k; ++i) ids[i] = scores[i].second;
}

#if defined(GRAPHENEDB_HNSW_SWEEP) && defined(GRAPHENEDB_QDRANT_DRIVER)
#include "hnsw_sweep.hpp"
#endif

int main(int argc, char** argv) try {
#if defined(GRAPHENEDB_HNSW_SWEEP) && defined(GRAPHENEDB_QDRANT_DRIVER)
  if (argc == 7 && std::string(argv[1]) == "sweep")
    return sweep(argv[2], argv[3], std::stoul(argv[4]), std::stoul(argv[5]), argv[6]);
#endif
  if (argc != 6) throw std::invalid_argument("engine count queries offset db_path");
  const std::string engine = argv[1];
  const auto count = std::stoul(argv[2]), queries = std::stoul(argv[3]), offset = std::stoul(argv[4]);
  if (!count || count > 100000 || count % 100 || !queries || queries > 200 || offset > 800)
    throw std::invalid_argument("invalid workload");
  GrapheneDB db;
#ifdef GRAPHENEDB_QDRANT_DRIVER
  if (engine == "export") {
    // Round-trip float32 values as JSON, records first then warmups and queries.
    auto emit = [](const Vec& v) {
      std::string line = "[";
      for (float x : v) {
        char buf[64];
        auto result = std::to_chars(buf, buf + sizeof(buf), x);
        if (result.ec != std::errc{}) throw std::runtime_error("float conversion");
        line.append(buf, result.ptr);
        line += ',';
      }
      line.back() = ']';
      std::cout << line << '\n';
    };
    for (unsigned i = 0; i < count; ++i) emit(unit(1000000 + i));
    for (int q = -5; q < int(queries); ++q)
      emit(unit(q < 0 ? 1500000 + q : 2000000 + (offset + q) * 7919));
    return 0;
  }
  if (engine == "faiss") throw std::invalid_argument("FAISS unavailable");
#else
  faiss::IndexFlatIP index(dim);
#endif
  std::vector<Vec> data;
  if (engine == "moolbase") {
    DBOptions opt;
    opt.dimension = dim;
    opt.vector_index_kind = VectorIndexKind::Flat;
    opt.fsync_on_commit = false;
    check(db.open(argv[5], opt));
  } else if (engine != "faiss" && engine != "reference") {
    throw std::invalid_argument("unknown engine");
  }
  for (unsigned i = 0; i < count; i += 100) {
    BatchInput batch;
    for (unsigned j = 0; j < 100; ++j) {
      auto v = unit(1000000 + i + j);
#ifndef GRAPHENEDB_QDRANT_DRIVER
      if (engine == "faiss") {
        index.add(1, v.data());
        continue;
      }
#endif
      if (engine == "reference") data.push_back(std::move(v));
      else {
        NodeInput n;
        n.content = "vector recall node " + std::to_string(i + j);
        n.vector = std::move(v);
        batch.nodes.push_back(std::move(n));
      }
    }
    if (engine == "moolbase") {
      BatchResult result;
      check(db.put_batch(batch, &result));
      if (result.node_ids.size() != 100) throw std::runtime_error("incomplete batch");
      for (unsigned j = 0; j < 100; ++j)
        if (result.node_ids[j] != i + j) throw std::runtime_error("unexpected ID");
    }
  }
  for (int q = -5; q < int(queries); ++q) {
    auto query = unit(q < 0 ? 1500000 + q : 2000000 + (offset + q) * 7919);
    std::array<int64_t, k> ids{};
    Clock::time_point start, end;
    if (engine == "moolbase") {
      start = Clock::now();
      auto results = db.vector_search(query, k);
      end = Clock::now();
      if (results.size() != k) throw std::runtime_error("short result");
      for (unsigned i = 0; i < k; ++i) ids[i] = results[i].node_id;
#ifndef GRAPHENEDB_QDRANT_DRIVER
    } else if (engine == "faiss") {
      std::array<float, k> scores{};
      start = Clock::now();
      index.search(1, query.data(), k, scores.data(), ids.data());
      end = Clock::now();
#endif
    } else {
      if (q < 0) continue;
      reference(data, query, ids);
    }
    if (q < 0) continue;
    std::cout << std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
    for (auto id : ids) std::cout << ' ' << id;
    std::cout << '\n';
  }
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
