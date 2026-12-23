#include "graphene/vector_index.hpp"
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

int main() {
  for (unsigned dim : {1, 7, 16, 31, 32, 33, 63, 100, 127, 384, 769, 1536}) exercise(dim);
}
