#include "graphene/db.hpp"
#include "graphene/vector_index.hpp"
#include "graphene/kdtree_index.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>

using namespace graphene;
using Vec = std::vector<float>;

static void check(bool ok, const char* what) {
  if (!ok) throw std::runtime_error(what);
}

static Vec random_vector(std::mt19937& rng, uint32_t dim) {
  std::normal_distribution<float> dist;
  Vec v(dim);
  for (auto& x : v) x = dist(rng);
  return v;
}

// A filtered search must equal the unfiltered ranking with rejected rows removed,
// including filters so selective that a fixed candidate window would miss them.
static void check_index(VectorIndex& index, uint32_t dim) {
  std::mt19937 rng(7);
  for (uint32_t id = 0; id < 600; ++id) check(bool(index.add(id, random_vector(rng, dim))), "add");
  for (uint32_t step : {1u, 2u, 97u, 599u, 1000u}) {
    const auto q = random_vector(rng, dim);
    const auto allowed = [step](uint32_t id) { return id % step == step - 1; };
    std::vector<uint32_t> expected;
    for (const auto& hit : index.search(q, 600))
      if (allowed(hit.node_id) && expected.size() < 5) expected.push_back(hit.node_id);
    const auto got = index.search_filtered(q, 5, allowed);
    check(got.size() == expected.size(), "filtered size");
    for (size_t i = 0; i < got.size(); ++i) check(got[i].node_id == expected[i], "filtered order");
    check(index.search_filtered(q, 0, allowed).empty(), "k of zero");
  }
}

static void check_database(const std::filesystem::path& root, VectorIndexKind kind, uint32_t dim) {
  std::filesystem::remove_all(root);
  GrapheneDB db;
  DBOptions options;
  options.dimension = dim;
  options.vector_index_kind = kind;
  check(bool(db.open(root, options)), "open");
  std::mt19937 rng(11);
  const auto q = random_vector(rng, dim);
  Vec opposite = q;
  for (auto& x : opposite) x = -x;
  for (int i = 0; i < 40; ++i) {
    NodeInput input;
    input.content = "row";
    input.vector = i == 39 ? opposite : random_vector(rng, dim);
    input.metadata["group"] = i % 10 == 9 ? "rare" : "common";
    check(bool(db.put_node(input)), "put");
  }
  const auto rare = [](const Node& n) { return n.metadata.at("group") == "rare"; };
  auto hits = db.vector_search_filtered(q, 10, rare);
  check(hits.size() == 4, "all rare rows");
  for (const auto& hit : hits) check(hit.node_id % 10 == 9, "only rare rows");
  check(std::is_sorted(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.score > b.score; }), "sorted");

  // Old snapshots rank like current ones: the opposite vector is not dropped.
  const auto before = db.snapshot();
  check(bool(db.delete_node(9)), "delete");
  check(db.vector_search_filtered(q, 10, rare).size() == 3, "deleted row hidden");
  check(db.vector_search_filtered(q, 10, rare, before).size() == 4, "old snapshot");
  const auto old = db.vector_search(q, 100, before);
  check(old.size() == 40, "old snapshot returns every visible row");
  check(old.back().node_id == 39 && old.back().score < -0.99, "opposite vector kept");
  check(db.vector_search_filtered(q, 5, {}).empty(), "empty filter");
  check(db.vector_search_filtered(Vec(dim + 1, 1), 5, rare).empty(), "bad dimension");
  check(bool(db.close()), "close");
  std::filesystem::remove_all(root);
}

int main() try {
  FlatVectorIndex flat(48);
  check_index(flat, 48);
  KDTreeVectorIndex tree(4);
  check_index(tree, 4);
  const auto root = std::filesystem::temp_directory_path() / "graphene_filtered_search_test";
  check_database(root, VectorIndexKind::Flat, 48);
  check_database(root, VectorIndexKind::KDTree, 4);
  std::cout << "filtered search tests passed\n";
  return 0;
} catch (const std::exception& e) {
  std::cerr << "FAIL " << e.what() << '\n';
  return 1;
}
