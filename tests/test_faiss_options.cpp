// FAISS backend: HNSW settings, exact scan for small data, filtered search,
// the derived graph cache and single ownership of stored vectors.
#include "graphene/db.hpp"
#include "graphene/faiss_index.hpp"
#include <faiss/IndexHNSW.h>
#include <faiss/IndexIDMap.h>
#include <faiss/impl/io.h>
#include <faiss/index_io.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <unordered_set>

using namespace graphene;
using Vec = std::vector<float>;
namespace fs = std::filesystem;

#define CHECK(condition) \
  do { if (!(condition)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #condition); } while (0)

static std::mt19937 rng(4711);

static Vec random_vector(size_t dim) {
  std::normal_distribution<float> dist(0.0f, 3.0f);
  Vec v(dim);
  for (auto& x : v) x = dist(rng);
  return v;
}

static double cosine_of(const Vec& a, const Vec& b) {
  double dot = 0, x = 0, y = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    dot += double(a[i]) * b[i];
    x += double(a[i]) * a[i];
    y += double(b[i]) * b[i];
  }
  return dot / std::sqrt(x * y);
}

template <class Allowed>
static std::vector<uint32_t> brute(const std::vector<Vec>& rows, const Vec& q, size_t k, Allowed allowed) {
  std::vector<std::pair<double, uint32_t>> scored;
  for (uint32_t i = 0; i < rows.size(); ++i)
    if (!rows[i].empty() && allowed(i)) scored.push_back({-cosine_of(rows[i], q), i});
  std::sort(scored.begin(), scored.end());
  std::vector<uint32_t> ids;
  for (size_t i = 0; i < std::min(k, scored.size()); ++i) ids.push_back(scored[i].second);
  return ids;
}

static std::vector<uint32_t> ids_of(const std::vector<SearchResult>& hits) {
  std::vector<uint32_t> ids;
  for (const auto& h : hits) ids.push_back(h.node_id);
  return ids;
}

static double recall(const std::vector<uint32_t>& got, const std::vector<uint32_t>& want) {
  size_t found = 0;
  for (auto id : want)
    found += std::count(got.begin(), got.end(), id);
  return want.empty() ? 1.0 : double(found) / double(want.size());
}

struct TempDir {
  fs::path path;
  TempDir() {
    path = fs::temp_directory_path() /
           ("graphenedb-faiss-options-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
            std::to_string(rng()));
    fs::create_directories(path);
  }
  ~TempDir() { std::error_code ignored; fs::remove_all(path, ignored); }
};

static DBOptions faiss_options(uint32_t dim, size_t threshold = 0) {
  DBOptions opt;
  opt.dimension = dim;
  opt.fsync_on_commit = false;
  opt.vector_index_kind = VectorIndexKind::Faiss;
  opt.faiss_exact_threshold = threshold;
  return opt;
}

static NodeInput node_of(const Vec& v) {
  NodeInput n;
  n.content = "row";
  n.vector = v;
  return n;
}

static std::vector<Vec> fill(GrapheneDB& db, size_t count, size_t dim) {
  std::vector<Vec> rows;
  BatchInput batch;
  for (size_t i = 0; i < count; ++i) {
    rows.push_back(random_vector(dim));
    batch.nodes.push_back(node_of(rows.back()));
  }
  BatchResult result;
  CHECK(bool(db.put_batch(batch, &result)));
  return rows;
}

static std::string report(const GrapheneDB& db) {
  std::string text;
  CHECK(bool(db.inspect(&text)));
  return text;
}

static bool has(const std::string& text, const std::string& part) {
  return text.find(part) != std::string::npos;
}

static std::string read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The graph stores unit vectors. Look for one row's stored bytes.
static bool cache_holds(const fs::path& dir, const Vec& v) {
  double norm = 0;
  for (float x : v) norm += double(x) * x;
  norm = std::sqrt(norm);
  Vec unit(v.size());
  for (size_t i = 0; i < v.size(); ++i) unit[i] = static_cast<float>(v[i] / norm);
  const std::string needle(reinterpret_cast<const char*>(unit.data()), unit.size() * sizeof(float));
  return has(read_file(dir / "graphene.hnsw"), needle);
}

static void check_settings() {
  TempDir dir;
  auto opt = faiss_options(32);
  opt.faiss_m = 3;
  GrapheneDB bad;
  CHECK(bad.open(dir.path, opt).code == ErrorCode::InvalidOption);
  opt.faiss_m = 16;
  opt.faiss_ef_construction = 0;
  CHECK(bad.open(dir.path, opt).code == ErrorCode::InvalidOption);
  opt.faiss_ef_construction = 64;
  opt.faiss_ef_search = 0;
  CHECK(bad.open(dir.path, opt).code == ErrorCode::InvalidOption);
  opt.faiss_ef_search = 80;
  std::vector<Vec> rows;
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    rows = fill(db, 500, 32);
    CHECK(db.vector_search(rows[7], 1).at(0).node_id == 7);
    const auto text = report(db);
    CHECK(has(text, "faiss_m=16\n") && has(text, "faiss_ef_construction=64\n"));
    CHECK(has(text, "faiss_ef_search=80\n"));
  }
  // A cache built with other graph settings is rebuilt rather than reused.
  opt.faiss_m = 24;
  GrapheneDB db;
  CHECK(bool(db.open(dir.path, opt)));
  CHECK(has(report(db), "vector_index_cache=none\n"));
  CHECK(db.vector_search(rows[9], 1).at(0).node_id == 9);
}

// The search effort setting reaches the graph, for built and restored graphs.
static void check_search_effort() {
  constexpr size_t kDim = 64;
  TempDir dir;
  auto opt = faiss_options(kDim);
  opt.faiss_m = 8;
  std::vector<Vec> rows, queries;
  for (int i = 0; i < 50; ++i) queries.push_back(random_vector(kDim));
  auto mean_recall = [&](const GrapheneDB& db) {
    double total = 0;
    for (const auto& q : queries)
      total += recall(ids_of(db.vector_search(q, 10)), brute(rows, q, 10, [](uint32_t) { return true; }));
    return total / double(queries.size());
  };
  double low = 0;
  {
    opt.faiss_ef_search = 1;
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    rows = fill(db, 4000, kDim);
    low = mean_recall(db);
  }
  opt.faiss_ef_search = 1024;
  GrapheneDB db;
  CHECK(bool(db.open(dir.path, opt)));
  CHECK(has(report(db), "vector_index_cache=restored\n"));
  const double high = mean_recall(db);
  std::printf("recall at ef_search 1: %.3f, at 1024: %.3f\n", low, high);
  CHECK(high >= 0.9 && high > low + 0.1);
}

static void check_small_data() {
  TempDir dir;
  std::vector<Vec> rows;
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, faiss_options(32, 4096))));
    rows = fill(db, 300, 32);
    for (int i = 0; i < 20; ++i) {
      const auto q = random_vector(32);
      CHECK(ids_of(db.vector_search(q, 10)) == brute(rows, q, 10, [](uint32_t) { return true; }));
    }
  }
  // No graph was built, so there is nothing to persist.
  CHECK(!fs::exists(dir.path / "graphene.hnsw"));
  GrapheneDB db;
  CHECK(bool(db.open(dir.path, faiss_options(32, 100))));
  CHECK(db.vector_search(rows[1], 1).at(0).node_id == 1);
  CHECK(bool(db.close()));
  CHECK(fs::exists(dir.path / "graphene.hnsw"));
}

static void check_filtered() {
  constexpr size_t kDim = 32, kRows = 4000;
  FaissVectorIndex index(kDim);
  std::vector<Vec> rows;
  std::vector<Node> batch;
  for (uint32_t i = 0; i < kRows; ++i) {
    rows.push_back(random_vector(kDim));
    Node n;
    n.id = i;
    n.vector = rows.back();
    batch.push_back(n);
  }
  CHECK(bool(index.add_batch(batch)));
  auto verify = [&](auto allowed, double floor) {
    double total = 0;
    for (int i = 0; i < 25; ++i) {
      const auto q = random_vector(kDim);
      const auto hits = index.search_filtered(q, 10, allowed);
      const auto want = brute(rows, q, 10, allowed);
      CHECK(hits.size() == want.size());
      std::unordered_set<uint32_t> seen;
      for (const auto& h : hits) {
        CHECK(allowed(h.node_id) && !rows[h.node_id].empty() && seen.insert(h.node_id).second);
        CHECK(std::abs(h.score - cosine_of(rows[h.node_id], q)) < 1e-4);
      }
      total += recall(ids_of(hits), want);
    }
    CHECK(total / 25 >= floor);
  };
  auto even = [](uint32_t id) { return id % 2 == 0; };
  auto rare = [](uint32_t id) { return id % 200 == 0; };
  verify(even, 0.95);
  verify(rare, 1.0);
  CHECK(index.search_filtered(rows[0], 10, [](uint32_t) { return false; }).empty());
  CHECK(index.search_filtered(rows[0], 0, even).empty());
  // Deletes, replacements and writes still in the buffer stay filtered.
  for (uint32_t i = 0; i < 300; ++i) {
    CHECK(bool(index.remove(i)));
    rows[i].clear();
  }
  for (uint32_t i = 300; i < 400; ++i) {
    rows[i] = random_vector(kDim);
    CHECK(bool(index.add(i, rows[i])));
  }
  verify(even, 0.95);
  verify(rare, 1.0);
  CHECK(index.search_filtered(rows[350], 1, even).at(0).node_id == 350);

  // The database path applies node filters through the same search.
  TempDir dir;
  GrapheneDB db;
  CHECK(bool(db.open(dir.path, faiss_options(kDim))));
  const auto stored = fill(db, 1000, kDim);
  const auto q = random_vector(kDim);
  const auto hits = db.vector_search_filtered(q, 10, [](const Node& n) { return n.id % 3 == 0; });
  CHECK(hits.size() == 10);
  for (const auto& h : hits) CHECK(h.node_id % 3 == 0);
  CHECK(recall(ids_of(hits), brute(stored, q, 10, [](uint32_t id) { return id % 3 == 0; })) >= 0.9);
}

static void check_persistence() {
  constexpr size_t kDim = 32;
  TempDir dir;
  const auto cache = dir.path / "graphene.hnsw";
  const auto opt = faiss_options(kDim);
  std::vector<Vec> rows;
  std::vector<uint32_t> before;
  const auto q = random_vector(kDim);
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    rows = fill(db, 800, kDim);
    before = ids_of(db.vector_search(q, 10));
  }
  CHECK(fs::exists(cache) && cache_holds(dir.path, rows[5]));
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    CHECK(has(report(db), "vector_index_cache=restored\n"));
    CHECK(ids_of(db.vector_search(q, 10)) == before);
    CHECK(bool(db.delete_node(5)));
    uint32_t added = 0;
    const auto extra = random_vector(kDim);
    CHECK(bool(db.put_node(node_of(extra), &added)));
    rows.push_back(extra);
    CHECK(db.vector_search(extra, 1).at(0).node_id == added);
  }
  // The deleted row's values are not carried into the saved cache.
  CHECK(!cache_holds(dir.path, rows[5]));
  CHECK(cache_holds(dir.path, rows[6]));
  const std::string old_cache = read_file(cache);
  const auto late = random_vector(kDim);
  uint32_t late_id = 0;
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    CHECK(has(report(db), "vector_index_cache=restored\n"));
    CHECK(db.vector_search(rows.back(), 1).at(0).node_id == rows.size() - 1);
    for (const auto& hit : db.vector_search(rows[5], 20)) CHECK(hit.node_id != 5);
    CHECK(bool(db.delete_node(6)));
    CHECK(bool(db.put_node(node_of(late), &late_id)));
    // Compaction erases rows from the database files, so the cache goes too.
    CHECK(bool(db.compact()));
    CHECK(!fs::exists(cache));
  }
  // A stale cache, as left by a crash, is checked row by row.
  { std::ofstream(cache, std::ios::binary | std::ios::trunc) << old_cache; }
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    CHECK(has(report(db), "vector_index_cache=restored\n"));
    CHECK(db.vector_search(late, 1).at(0).node_id == late_id);
    for (const auto& hit : db.vector_search(rows[6], 20)) CHECK(hit.node_id != 6);
  }
  // Damage is detected and the graph is rebuilt from the rows.
  std::string damaged = read_file(cache);
  damaged[damaged.size() / 2] ^= 0x40;
  { std::ofstream(cache, std::ios::binary | std::ios::trunc) << damaged; }
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    CHECK(has(report(db), "vector_index_cache=none\n"));
    CHECK(db.vector_search(late, 1).at(0).node_id == late_id);
  }
  for (const std::string junk : {std::string(), std::string("MBHNSW01"), old_cache.substr(0, 100)}) {
    { std::ofstream(cache, std::ios::binary | std::ios::trunc) << junk; }
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    CHECK(db.vector_search(late, 1).at(0).node_id == late_id);
  }
  // Another backend's compaction also removes it, and it can be turned off.
  {
    auto flat = opt;
    flat.vector_index_kind = VectorIndexKind::Flat;
    { std::ofstream(cache, std::ios::binary | std::ios::trunc) << old_cache; }
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, flat)));
    CHECK(bool(db.compact()));
    CHECK(!fs::exists(cache));
  }
  auto off = opt;
  off.persist_vector_index = false;
  GrapheneDB db;
  CHECK(bool(db.open(dir.path, off)));
  CHECK(db.vector_search(late, 1).at(0).node_id == late_id);
  CHECK(bool(db.close()));
  CHECK(!fs::exists(cache));
}

static uint64_t checksum(const std::string& bytes) {
  uint64_t hash = 1469598103934665603ULL;
  for (unsigned char c : bytes) {
    hash ^= c;
    hash *= 1099511628211ULL;
  }
  return hash;
}

// Rewrite a one-graph cache with a damaged graph and a matching checksum.
static std::string tamper(const std::string& cache, const std::function<void(faiss::IndexHNSW&)>& damage) {
  uint64_t slots = 0, size = 0;
  std::memcpy(&slots, cache.data() + 24, sizeof(slots));
  const size_t at = 32 + slots * sizeof(uint64_t);
  std::memcpy(&size, cache.data() + at, sizeof(size));
  faiss::VectorIOReader reader;
  reader.data.assign(cache.begin() + at + 8, cache.begin() + at + 8 + size);
  std::unique_ptr<faiss::Index> index(faiss::read_index(&reader));
  auto* map = dynamic_cast<faiss::IndexIDMap2*>(index.get());
  CHECK(map);
  damage(dynamic_cast<faiss::IndexHNSW&>(*map->index));
  faiss::VectorIOWriter writer;
  faiss::write_index(index.get(), &writer);
  std::string out = cache.substr(0, at);
  size = writer.data.size();
  out.append(reinterpret_cast<const char*>(&size), sizeof(size));
  out.append(reinterpret_cast<const char*>(writer.data.data()), writer.data.size());
  const uint64_t sum = checksum(out);
  out.append(reinterpret_cast<const char*>(&sum), sizeof(sum));
  return out;
}

// A crafted cache with a valid checksum must not reach graph traversal.
static void check_hostile_cache() {
  constexpr size_t kDim = 16;
  TempDir dir;
  const auto cache = dir.path / "graphene.hnsw";
  const auto opt = faiss_options(kDim);
  std::vector<Vec> rows;
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    rows = fill(db, 200, kDim);
    CHECK(db.vector_search(rows[3], 1).at(0).node_id == 3);
  }
  const std::string good = read_file(cache);
  const std::vector<std::function<void(faiss::IndexHNSW&)>> damages = {
      [](faiss::IndexHNSW& g) { g.hnsw.neighbors[0] = 1000000; },
      [](faiss::IndexHNSW& g) { g.hnsw.entry_point = 5000; },
      [](faiss::IndexHNSW& g) { g.hnsw.max_level = 40; },
      [](faiss::IndexHNSW& g) { g.hnsw.levels[1] = 900; },
      [](faiss::IndexHNSW& g) { g.hnsw.offsets[1] += 1000000; }};
  for (const auto& damage : damages) {
    { std::ofstream(cache, std::ios::binary | std::ios::trunc) << tamper(good, damage); }
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, opt)));
    CHECK(has(report(db), "vector_index_cache=none\n"));
    CHECK(db.vector_search(rows[3], 1).at(0).node_id == 3);
  }
  // The same rewrite without damage is accepted.
  { std::ofstream(cache, std::ios::binary | std::ios::trunc) << tamper(good, [](faiss::IndexHNSW&) {}); }
  GrapheneDB db;
  CHECK(bool(db.open(dir.path, opt)));
  CHECK(has(report(db), "vector_index_cache=restored\n"));
}

// The index is the only holder of live vectors; callers still get exact values.
static void check_vector_ownership() {
  constexpr size_t kDim = 16;
  TempDir dir;
  std::vector<Vec> rows;
  {
    GrapheneDB db;
    CHECK(bool(db.open(dir.path, faiss_options(kDim))));
    rows = fill(db, 20, kDim);
    const auto single = random_vector(kDim);
    CHECK(bool(db.put_node(node_of(single))));
    rows.push_back(single);
    for (uint32_t i = 0; i < rows.size(); ++i) CHECK(db.get_node(i)->vector == rows[i]);
    const auto snap = db.snapshot();
    CHECK(bool(db.delete_node(3)));
    CHECK(db.get_node(3, snap)->vector == rows[3]);
    CHECK(db.vector_search(rows[3], 1, snap).at(0).node_id == 3);
    std::string validation;
    CHECK(bool(db.validate(&validation)));
    CHECK(bool(db.compact()));
    CHECK(db.get_node(4)->vector == rows[4]);
  }
  auto flat = faiss_options(kDim);
  flat.vector_index_kind = VectorIndexKind::Flat;
  GrapheneDB db;
  CHECK(bool(db.open(dir.path, flat)));
  for (uint32_t i = 0; i < rows.size(); ++i)
    if (i != 3) CHECK(db.get_node(i)->vector == rows[i]);
}

int main() {
  try {
    check_settings();
    check_search_effort();
    check_small_data();
    check_filtered();
    check_persistence();
    check_hostile_cache();
    check_vector_ownership();
  } catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
  }
  return 0;
}
