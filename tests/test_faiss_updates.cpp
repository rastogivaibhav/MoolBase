#include "graphene/faiss_index.hpp"

#include <random>
#include <stdexcept>
#include <unordered_set>

using namespace graphene;
using Vec = std::vector<float>;

static void check(bool ok) {
  if (!ok) throw std::runtime_error("FAISS update invariant failed");
}

int main() {
  std::mt19937 rng(123);
  std::normal_distribution<float> dist;
  auto generate = [&] {
    Vec v(32);
    for (float& x : v) x = dist(rng);
    return v;
  };
  // Exercise graph destruction as well as replacement under LeakSanitizer.
  for (int pass = 0; pass < 5; ++pass) {
    FaissVectorIndex index(32);
    for (unsigned id = 0; id < 256; ++id) check(bool(index.add(id, generate())));
    check(index.search(generate(), 10).size() == 10);
    check(!index.add(300, Vec(33)));
    for (unsigned id = 256; id < 300; ++id) {
      auto v = generate();
      check(bool(index.add(id, v)));
      auto hits = index.search(v, 10);
      check(hits.size() == 10 && hits.front().node_id == id);
    }
    for (unsigned i = 0; i < 5; ++i) {
      auto v = generate();
      check(bool(index.add(i, v)));
      auto hits = index.search(v, 10);
      check(hits.size() == 10 && hits.front().node_id == i && hits.front().score > .999);
    }
    auto old = generate();
    auto replacement = old;
    for (auto& x : replacement) x = -x;
    check(bool(index.add(42, old)));
    check(index.search(old, 1).at(0).node_id == 42);
    check(bool(index.remove(42)));
    check(bool(index.remove(42)));
    check(index.search(old, 1).at(0).node_id != 42);
    check(bool(index.add(42, replacement)));
    check(index.search(old, 1).at(0).node_id != 42);
    check(index.search(replacement, 1).at(0).node_id == 42);
    for (unsigned id = 0; id < 295; ++id) check(bool(index.remove(id)));
    auto hits = index.search(old, 20);
    std::unordered_set<uint32_t> seen;
    for (auto h : hits) check(h.node_id >= 295 && seen.insert(h.node_id).second);
    check(seen.size() == 5);
    for (unsigned id = 295; id < 300; ++id) check(bool(index.remove(id)));
    check(index.search(old, 2).empty());
    check(bool(index.add(42, old)));
    check(index.search(old, 1).at(0).node_id == 42);
  }
}
