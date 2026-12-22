#include "graphene/faiss_index.hpp"
#include "graphene/db.hpp"
#include <atomic>
#include <chrono>
#include <thread>

#include <random>
#include <stdexcept>
#include <unordered_set>

using namespace graphene;
using Vec = std::vector<float>;

static void check(bool ok) {
  if (!ok) throw std::runtime_error("FAISS update invariant failed");
}

// An odd dimension exercises the SIMD tail. Probe every row so a swap
// during erase cannot silently associate an ID with its former neighbor.
static void check_packed_rows() {
  FaissVectorIndex index(17);
  auto axis = [](size_t i) {
    Vec v(17);
    v.at(i) = static_cast<float>(i + 1);
    return v;
  };
  check(bool(index.add(0, axis(0))));
  check(index.search(axis(0), 1).at(0).node_id == 0);
  std::vector<Node> batch;
  for (unsigned i = 1; i < 16; ++i) {
    Node n;
    n.id = i;
    n.vector = axis(i);
    batch.push_back(n);
  }
  check(bool(index.add_batch(batch)));
  check(bool(index.remove(3)));
  check(bool(index.add(5, axis(16))));
  check(bool(index.add(3, Vec(17, 0))));
  for (unsigned i = 0; i < 16; ++i) {
    if (i == 3) continue;
    auto hits = index.search(axis(i == 5 ? 16 : i), 16);
    check(hits.size() == 16 && hits.front().node_id == i);
    check(hits.front().score == 1);
    std::unordered_set<uint32_t> seen;
    for (const auto& hit : hits) {
      check(seen.insert(hit.node_id).second);
      if (hit.node_id != i) check(hit.score == 0);
    }
  }
}

// Exercise the graph/flat merge at k=1, at a tied cutoff, and with
// k larger than the live set. The original graph contains one hit.
static void check_merge_order() {
  FaissVectorIndex index(17);
  const Vec q(17, 1);
  check(bool(index.add(100, q)));
  check(index.search(q, 1).at(0).node_id == 100);
  std::vector<Node> batch;
  for (unsigned i = 0; i < 16; ++i) {
    Node n;
    n.id = 15 - i;
    n.vector.assign(17, 0);
    n.vector[i] = 1;
    batch.push_back(n);
  }
  check(bool(index.add_batch(batch)));
  // At k=16 all tied candidates fit inside the second graph's
  // per-graph result even if the worker already published it.
  for (size_t k : {1u, 16u, 30u}) {
    auto hits = index.search(q, k);
    check(hits.size() == std::min<size_t>(k, 17) && hits.front().node_id == 100);
    for (size_t i = 1; i < hits.size(); ++i)
      check(hits[i].node_id == i - 1 && hits[i].score <= hits[i - 1].score);
  }
}

static void check_slot_mask() {
  FaissVectorIndex index(16);
  std::unordered_set<uint32_t> live;
  for (uint32_t i = 0; i < 193; ++i) {
    uint32_t id = 0xffffffffu - i * 1009;
    Vec v(16, 0);
    v[i % 16] = 1;
    live.insert(id);
    check(bool(index.add(id, v)));
  }
  check(index.search(Vec(16, 1), 5).size() == 5);
  for (uint32_t i : {0u, 63u, 64u, 127u, 128u, 192u}) {
    uint32_t id = 0xffffffffu - i * 1009;
    check(bool(index.remove(id)));
    check(bool(index.remove(id)));
    live.erase(id);
  }
  auto hits = index.search(Vec(16, 1), 193);
  for (const auto& h : hits) check(live.erase(h.node_id) == 1);
  check(live.empty());
}

static void check_buffer() {
  FaissVectorIndex index(32);
  std::mt19937 rng(987);
  std::normal_distribution<float> dist;
  auto make = [&](unsigned id) {
    Node n;
    n.id = id;
    n.vector.resize(32);
    for (auto& x : n.vector) x = dist(rng);
    return n;
  };
  auto seed = make(0);
  check(bool(index.add(0, seed.vector)));
  check(index.search(seed.vector, 1).at(0).node_id == 0);
  std::vector<Node> batch;
  for (unsigned i = 1; i <= 4096; ++i) batch.push_back(make(i));
  check(bool(index.add_batch(batch)));
  auto visible = [&](const Node& node) {
    auto hits = index.search(node.vector, 10);
    check(hits.size() == 10 && hits.front().node_id == node.id);
    std::unordered_set<uint32_t> ids;
    for (auto hit : hits) check(ids.insert(hit.node_id).second);
  };
  visible(seed);
  visible(batch.front());
  visible(batch.back());
  // Race the worker with a delete, ID reuse, and another full commit.
  check(bool(index.remove(1)));
  check(index.search(batch.front().vector, 1).at(0).node_id != 1);
  auto replacement = make(1);
  check(bool(index.add(1, replacement.vector)));
  visible(replacement);
  for (auto& n : batch) n.id += 4096;
  // Different vectors avoid ties with the first commit.
  for (auto& n : batch) n = make(n.id);
  check(bool(index.add_batch(batch)));
  visible(batch.front());
  visible(batch.back());
  visible(replacement);
#ifdef GRAPHENEDB_HNSW_SWEEP
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
  while (index.benchmark_buffered() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  check(!index.benchmark_buffered() && index.benchmark_graph_size() >= 8193);
  visible(replacement);
  visible(batch.back());
#endif
  // Fill more than both active blocks, then erase and reuse IDs while
  // the queued flat segments drain. Each commit stays searchable.
  for (unsigned block = 0; block < 4; ++block) {
    for (unsigned i = 0; i < batch.size(); ++i) batch[i] = make(10000 + 4096 * block + i);
    check(bool(index.add_batch(batch)));
    visible(batch.front());
    visible(batch.back());
  }
  std::unordered_map<unsigned, Node> reused;
  for (unsigned id : {10000u, 14096u, 18192u, 22288u}) {
    check(bool(index.remove(id)));
    auto current = make(id);
    reused.emplace(id, current);
    check(bool(index.add(id, current.vector)));
    visible(current);
  }
#ifdef GRAPHENEDB_HNSW_SWEEP
  // A rotated prefix must not resurrect old versions after the final swap.
  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
  while (index.benchmark_buffered() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  check(!index.benchmark_buffered());
  visible(replacement);
  visible(batch.back());
  for (unsigned id : {10000u, 14096u, 18192u, 22288u}) visible(reused.at(id));
#endif
  // A commit larger than the active block must not deadlock or split.
  batch.push_back(make(8193));
  check(bool(index.add_batch(batch)));
  visible(batch.front());
  visible(batch.back());
  check(bool(index.add(8194, make(8194).vector)));
}

static void check_restart() {
  namespace fs = std::filesystem;
  auto path = fs::temp_directory_path() / ("graphenedb-faiss-" +
              std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  check(fs::create_directory(path));
  DBOptions opt;
  opt.dimension = 32;
  opt.fsync_on_commit = true;
  opt.vector_index_kind = VectorIndexKind::Faiss;
  NodeInput old;
  old.content = "before";
  old.vector = Vec(32, 0);
  old.vector[0] = 1;
  NodeInput fresh = old;
  fresh.content = "after";
  fresh.vector[1] = 1;
  GrapheneDB db;
  check(bool(db.open(path, opt)));
  check(bool(db.put_node(old)));
  auto snapshot = db.snapshot();
  check(db.vector_search(old.vector, 1).at(0).node_id == 0);
  BatchInput batch;
  batch.delete_node_ids.push_back(0);
  batch.nodes.push_back(fresh);
  NodeInput other = fresh;
  other.content = "other";
  other.vector[0] = -1;
  batch.nodes.push_back(other);
  BatchResult result;
  check(bool(db.put_batch(batch, &result)));
  check(db.vector_search(old.vector, 1, snapshot).at(0).node_id == 0);
  check(db.vector_search(old.vector, 1).at(0).node_id == 1);
  check(bool(db.close()));
  for (auto kind : {VectorIndexKind::Flat, VectorIndexKind::Faiss}) {
    opt.vector_index_kind = kind;
    GrapheneDB reopened;
    check(bool(reopened.open(path, opt)));
    check(bool(reopened.validate()));
    check(!reopened.get_node(0) && reopened.node_count() == 2);
    auto hits = reopened.vector_search(fresh.vector, 2);
    check(hits.size() == 2 && hits.front().node_id == 1 && hits.back().node_id == 2);
    check(bool(reopened.close()));
  }
  fs::remove_all(path);
}

int main() {
  check_restart();
  check_merge_order();
  check_slot_mask();
  check_packed_rows();
  check_buffer();
  std::mt19937 rng(123);
  std::normal_distribution<float> dist;
  auto generate = [&] {
    Vec v(32);
    for (float& x : v) x = dist(rng);
    return v;
  };
  {
    FaissVectorIndex batched(32);
    std::vector<Node> nodes(128);
    for (unsigned i = 0; i < nodes.size(); ++i) {
      nodes[i].id = 2 * i;
      nodes[i].vector = generate();
    }
    auto bad = nodes;
    bad.back().vector.pop_back();
    check(!batched.add_batch(bad));
    check(batched.search(nodes.front().vector, 1).empty());
    check(bool(batched.add_batch(nodes)));
    check(batched.search(nodes.front().vector, 1).at(0).node_id == 0);
    for (auto& node : nodes) node.vector = generate();
    bad = nodes;
    bad.back().id = bad.front().id;
    check(!batched.add_batch(bad));
    check(bool(batched.remove(0)));
    check(bool(batched.add_batch(nodes)));
    for (const auto& node : nodes) {
      auto hits = batched.search(node.vector, 10);
      check(hits.size() == 10 && hits.front().node_id == node.id);
      std::unordered_set<uint32_t> ids;
      for (auto hit : hits) check(ids.insert(hit.node_id).second);
    }
  }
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

  // Trigger a compaction, then race snapshot construction with further
  // deletes, overwrites, appends and readers. Only live IDs may survive.
  FaissVectorIndex index(32);
  for (unsigned i = 0; i < 2048; ++i) check(bool(index.add(i, generate())));
  const auto query = generate();
  check(index.search(query, 10).size() == 10);
  for (unsigned i = 0; i < 256; ++i) check(bool(index.remove(i)));
  std::atomic<bool> valid{true};
  std::jthread reader([&](std::stop_token stop) {
    while (!stop.stop_requested()) {
      auto hits = index.search(query, 10);
      if (hits.size() != 10) valid = false;
      for (auto hit : hits) if (hit.node_id < 256) valid = false;
      std::this_thread::yield();
    }
  });
  std::vector<Vec> probes;
  for (unsigned i = 0; i < 64; ++i) {
    probes.push_back(generate());
    check(bool(index.remove(256 + i)));
    std::vector<Node> changes(2);
    changes[0].id = 512 + i;
    changes[0].vector = probes.back();
    changes[1].id = 2048 + i;
    changes[1].vector = generate();
    check(bool(index.add_batch(changes)));
  }
  reader.request_stop();
  reader.join();
  check(valid);
#ifdef GRAPHENEDB_HNSW_SWEEP
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while ((index.benchmark_graph_size() >= 2048 || index.benchmark_buffered()) &&
         std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  check(index.benchmark_graph_size() >= 1792 && index.benchmark_graph_size() < 2048);
#endif
  for (unsigned i = 0; i < probes.size(); ++i) {
    auto hits = index.search(probes[i], 10);
    check(hits.size() == 10 && hits.front().node_id == 512 + i);
    for (auto h : hits) check(h.node_id >= 320);
  }
  // Destruction while another rebuild is eligible must cancel and join.
  for (unsigned i = 320; i < 640; ++i) check(bool(index.remove(i)));
}
