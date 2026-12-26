// A crash after graphene.data is replaced but before the WAL is truncated
// leaves a WAL that overlaps newer data. Recovery must converge on that data.
#include "graphene/db.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>

using namespace graphene;
namespace fs = std::filesystem;

namespace {

void check(bool ok, const std::string& what) {
  if (!ok) throw std::runtime_error(what);
}
void check(const Status& status, const std::string& what) {
  check(static_cast<bool>(status), what + ": " + status.message);
}

DBOptions options() {
  DBOptions o;
  o.dimension = 2;
  return o;
}

uint32_t put(GrapheneDB& db, const std::string& content) {
  NodeInput n;
  n.content = content;
  n.vector = {1.0f, 0.5f};
  uint32_t id = 0;
  check(db.put_node(n, &id), "put " + content);
  return id;
}

void link(GrapheneDB& db, uint32_t from, uint32_t to) {
  EdgeInput e;
  e.from = from;
  e.to = to;
  e.confidence = 0.5;
  check(db.put_edge(e), "put edge");
}

// Checkpoint, then restore the pre-checkpoint WAL: the on-disk crash state.
void crash_before_truncate(GrapheneDB& db, const fs::path& dir) {
  const auto wal = dir / "graphene.wal";
  const auto saved = dir / "saved.wal";
  fs::copy_file(wal, saved, fs::copy_options::overwrite_existing);
  check(db.compact(), "checkpoint");
  check(db.close(), "close");
  fs::copy_file(saved, wal, fs::copy_options::overwrite_existing);
}

void deleted_last_node(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  put(db, "keep");
  const auto gone = put(db, "gone");
  check(db.compact(), "first checkpoint");
  check(db.delete_node(gone), "delete");
  const auto snapshot = db.snapshot();
  crash_before_truncate(db, dir);
  check(db.open(dir, options()), "reopen");
  check(db.node_count() == 1 && !db.get_node(gone), "deleted node stays deleted");
  check(db.snapshot() >= snapshot, "snapshot does not go backwards");
  check(db.validate(), "validate");
}

void edge_to_deleted_node_is_not_resurrected(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  const auto keep = put(db, "keep");
  const auto gone = put(db, "gone");
  check(db.compact(), "first checkpoint");
  link(db, keep, gone);
  check(db.delete_node(gone), "delete");
  crash_before_truncate(db, dir);
  check(db.open(dir, options()), "reopen");
  // The WAL still names the old ID. Reusing it would revive the old edge.
  const auto fresh = put(db, "fresh");
  check(fresh != gone, "ID named by the WAL must not be reused");
  check(db.edge_count() == 0 && db.outgoing_edges(keep).empty(), "old edge stays hidden");
  link(db, keep, fresh);
  check(db.close(), "close");
  check(db.open(dir, options()), "second reopen");
  check(db.node_count() == 2 && db.edge_count() == 1, "new writes survive");
  check(db.compact(), "checkpoint after recovery");
  check(db.close(), "close again");
  check(db.open(dir, options()), "third reopen");
  check(db.node_count() == 2 && db.edge_count() == 1, "state after checkpoint");
  check(db.validate(), "validate");
}

// These must stay errors: the WAL does not explain the missing node.
void unexplained_edge_endpoint_is_corruption(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  const auto a = put(db, "a");
  const auto b = put(db, "b");
  check(db.compact(), "checkpoint");
  link(db, a, b);
  check(db.close(), "close");
  std::ofstream(dir / "graphene.data", std::ios::trunc).close();
  const auto status = db.open(dir, options());
  check(!status && status.code == ErrorCode::EdgeInvalid, "lost endpoint must fail open");
}

void delete_without_data_file_is_corruption(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  const auto a = put(db, "a");
  check(db.compact(), "checkpoint");
  check(db.delete_node(a), "delete");
  check(db.close(), "close");
  fs::remove(dir / "graphene.data");
  const auto status = db.open(dir, options());
  check(!status && status.code == ErrorCode::NodeNotFound, "missing data file must fail open");
}

std::string visible_state(const GrapheneDB& db, uint32_t id_limit) {
  std::ostringstream out;
  for (uint32_t id = 0; id < id_limit; ++id) {
    if (const auto node = db.get_node(id)) {
      out << id << ":" << node->content;
      if (node->lattice) out << "@" << node->lattice->q;
      for (const auto& edge : db.outgoing_edges(id)) out << " " << edge.id << ">" << edge.to;
      out << "\n";
    }
  }
  return out.str();
}

// Random writes and deletes, crashing in the checkpoint window repeatedly.
void random_histories_converge(const fs::path& dir) {
  for (uint32_t seed = 0; seed < 6; ++seed) {
    std::mt19937 random(seed);
    const auto path = dir / std::to_string(seed);
    const auto label = "seed " + std::to_string(seed);
    GrapheneDB db;
    check(db.open(path, options()), label + " open");
    std::vector<uint32_t> live;
    uint32_t id_limit = 0;
    for (int crash = 0; crash < 3; ++crash) {
      for (int step = 0; step < 30; ++step) {
        const auto choice = random() % 10;
        if (live.size() < 2 || choice < 4) {
          NodeInput n;
          n.content = "n" + std::to_string(random());
          n.vector = {1.0f, 0.5f};
          // Few coordinates, so later nodes reuse the cells of deleted ones.
          const LatticeCoord cell{static_cast<int32_t>(random() % 6), 0, 0};
          bool occupied = false;
          for (auto id : live) {
            const auto node = db.get_node(id);
            occupied = occupied || (node->lattice && node->lattice->q == cell.q);
          }
          if (!occupied) n.lattice = cell;
          uint32_t id = 0;
          check(db.put_node(n, &id), label + " put");
          live.push_back(id);
          id_limit = std::max(id_limit, id + 1);
        } else if (choice < 7) {
          const auto from = random() % live.size();
          const auto to = (from + 1 + random() % (live.size() - 1)) % live.size();
          link(db, live[from], live[to]);
        } else {
          const auto victim = random() % live.size();
          check(db.delete_node(live[victim]), label + " delete");
          live.erase(live.begin() + static_cast<std::ptrdiff_t>(victim));
        }
      }
      const auto before = visible_state(db, id_limit);
      const auto nodes = db.node_count();
      const auto edges = db.edge_count();
      crash_before_truncate(db, path);
      check(db.open(path, options()), label + " reopen");
      check(visible_state(db, id_limit) == before, label + " state changed");
      check(db.node_count() == nodes && db.edge_count() == edges, label + " counts changed");
      check(db.validate(), label + " validate");
    }
  }
}

} // namespace

int main() {
  const auto root = fs::temp_directory_path() /
      ("graphenedb_overlap_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  const std::pair<const char*, std::function<void(const fs::path&)>> cases[] = {
      {"deleted_last_node", deleted_last_node},
      {"edge_to_deleted_node_is_not_resurrected", edge_to_deleted_node_is_not_resurrected},
      {"unexplained_edge_endpoint_is_corruption", unexplained_edge_endpoint_is_corruption},
      {"delete_without_data_file_is_corruption", delete_without_data_file_is_corruption},
      {"random_histories_converge", random_histories_converge}};
  int failures = 0;
  for (const auto& [name, run] : cases) {
    try {
      run(root / name);
      std::cout << "PASS " << name << "\n";
    } catch (const std::exception& e) {
      ++failures;
      std::cout << "FAIL " << name << ": " << e.what() << "\n";
    }
  }
  std::error_code ec;
  fs::remove_all(root, ec);
  return failures ? 1 : 0;
}
