#include "graphene/vector_index.hpp"
#include "graphene/db.hpp"
#include <chrono>
#include <filesystem>
#include <map>
#include <random>
#include <stdexcept>

using namespace graphene;
using Vec = std::vector<float>;

static void check(bool ok) {
  if (!ok) throw std::runtime_error("flat index mismatch");
}

static void exercise(uint32_t dim) {
  FlatVectorIndex index(dim);
  std::map<uint32_t, Vec> rows;
  std::mt19937 rng(dim);
  std::normal_distribution<float> dist;
  auto generate = [&] {
    Vec v(dim);
    for (auto& x : v) x = dist(rng);
    return v;
  };
  auto add = [&](uint32_t id, Vec v) {
    check(bool(index.add(id, v)));
    rows[id] = std::move(v);
  };
  auto verify = [&](const Vec& q, size_t k) {
    std::vector<SearchResult> expected;
    for (const auto& [id, v] : rows) {
      double dot = 0, nq = 0, nv = 0;
      for (size_t i = 0; i < dim; ++i) {
        dot += double(q[i]) * v[i];
        nq += double(q[i]) * q[i];
        nv += double(v[i]) * v[i];
      }
      if (nq && nv) expected.push_back({id, dot / (std::sqrt(nq) * std::sqrt(nv))});
    }
    std::sort(expected.begin(), expected.end(), [](const auto& a, const auto& b) {
      return a.score == b.score ? a.node_id < b.node_id : a.score > b.score;
    });
    auto got = index.search(q, k);
    check(got.size() == std::min(k, expected.size()));
    for (size_t i = 0; i < got.size(); ++i) {
      check(got[i].node_id == expected[i].node_id);
      check(got[i].score == expected[i].score);
    }
  };
  const auto q = generate();
  add(90, q);
  add(1, q);
  add(2, Vec(dim));
  Vec close = q;
  close.back() = std::nextafter(close.back(), 0.0f);
  add(3, close);
  verify(q, 1);
  for (unsigned i = 4; i < 70; ++i) add(i, generate());
  verify(q, 100);
  verify(Vec(dim), 5);
  verify(q, 0);
  check(!index.add(1, Vec(dim + 1)));
  check(index.search(Vec(dim + 1), 2).empty());
  for (unsigned id : {1u, 1u, 69u, 90u, 2u, 66u}) {
    check(bool(index.remove(id)));
    rows.erase(id);
    verify(q, 100);
  }
  add(1, q);
  add(1, Vec(dim, -3.0f));
  add(4, Vec(dim, 1e30f));
  add(5, Vec(dim, 1e-30f));
  verify(q, 100);
  for (int i = 0; i < 30; ++i) verify(generate(), 10);
  // Fill the heap before inserting near-duplicates. Include cancellation,
  // negative cutoffs, very small and very large scales, and odd tails.
  for (unsigned id = 100; id < 132; ++id) {
    Vec v = q;
    v[id % dim] += (int(id) - 116) * 1e-6f;
    add(id, v);
  }
  for (float scale : {1.0f, -1.0f, 1e-30f, 1e30f, 1e-11f, 1e10f}) {
    Vec v = q;
    for (auto& x : v) x *= scale;
    verify(v, 1);
    verify(v, 10);
    verify(v, 80);
  }
  Vec alternating(dim);
  for (unsigned i = 0; i < dim; ++i) alternating[i] = (i % 2 ? -1.f : 1.f);
  add(150, Vec(dim, 1));
  add(151, alternating);
  verify(alternating, 8);
}

static void check_flat_storage() {
  namespace fs = std::filesystem;
  const auto path = fs::temp_directory_path() /
      ("flat-storage-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  check(fs::create_directory(path));
  DBOptions options;
  options.dimension = 33;
  options.vector_index_kind = VectorIndexKind::Flat;
  options.fsync_on_commit = true;
  GrapheneDB db;
  check(bool(db.open(path.string(), options)));
  auto row = [](unsigned id) {
    NodeInput n;
    n.content = std::to_string(id);
    n.vector = Vec(33, 0);
    n.vector[0] = 1;
    n.vector[32] = float(id);
    return n;
  };
  for (unsigned i = 0; i < 1025; i += 41) {
    BatchInput batch;
    for (unsigned j = i; j < i + 41; ++j) batch.nodes.push_back(row(j));
    check(bool(db.put_batch(batch)));
  }
  auto snap = db.snapshot();
  auto copy = db.get_node(0).value();
  copy.vector.back() = -1;
  check(db.get_node(0).value().vector == row(0).vector);
  check(bool(db.delete_node(0))); // Move the last row into the first slot.
  BatchInput replace;
  replace.delete_node_ids = {1024, 2};
  replace.nodes = {row(1025), row(1026), row(1027)};
  check(bool(db.put_batch(replace)));
  for (unsigned id : {0u, 1024u, 2u}) {
    check(!db.get_node(id));
    check(db.get_node(id, snap).value().vector == row(id).vector);
  }
  check(db.vector_search(row(0).vector, 1, snap).at(0).node_id == 0);
  auto verify = [&] {
    check(db.node_count() == 1025);
    for (unsigned id = 1; id <= 1027; ++id)
      if (id != 2 && id != 1024) check(db.get_node(id).value().vector == row(id).vector);
    check(db.vector_search(row(1).vector, 1).at(0).node_id == 1);
    check(bool(db.validate()));
  };
  verify();
  check(bool(db.close()));
  check(bool(db.open(path.string(), options)));
  verify();
  check(bool(db.close()));
  fs::remove_all(path);
}

int main() {
  // Exercise release and reallocation of the second block after swap removal.
  FlatVectorIndex index(33);
  Vec x(33), y(33);
  x[0] = y[32] = 1;
  for (unsigned id = 0; id < 8192; ++id) check(bool(index.add(id, x)));
  check(bool(index.add(8192, y)));
  check(bool(index.remove(0)));
  check(index.search(y, 1).at(0).node_id == 8192);
  check(bool(index.add(8192, x)));
  check(bool(index.add(0, y)));
  check(index.search(y, 1).at(0).node_id == 0);
  check_flat_storage();
  for (unsigned dim : {1, 7, 16, 31, 32, 33, 63, 100, 127, 384, 769, 1536}) exercise(dim);
}
