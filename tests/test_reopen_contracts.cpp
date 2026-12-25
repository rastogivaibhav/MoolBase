// Contracts that must hold across close, checkpoint, reopen and a second open:
// exact numbers, never-reused IDs, and one writer per database directory.
#include "graphene/db.hpp"
#include "graphene/platform.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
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

uint32_t link(GrapheneDB& db, uint32_t from, uint32_t to, double confidence = 0.5) {
  EdgeInput e;
  e.from = from;
  e.to = to;
  e.confidence = confidence;
  uint32_t id = 0;
  check(db.put_edge(e, &id), "put edge");
  return id;
}

void set_environment(const char* name, const char* value) {
#ifdef _WIN32
  _putenv_s(name, value ? value : "");
#else
  if (value) ::setenv(name, value, 1);
  else ::unsetenv(name);
#endif
}

ExtractionInput extraction(double confidence) {
  ExtractionInput input;
  input.source_id = "source";
  input.extraction_run_id = "run";
  for (const char* id : {"a", "b"}) {
    ExtractionNode node;
    node.external_id = id;
    node.content = id;
    node.vector = {1.0f, 0.5f};
    input.nodes.push_back(node);
  }
  ExtractionRelation relation;
  relation.from_external_id = "a";
  relation.to_external_id = "b";
  relation.confidence = confidence;
  relation.bond_strength = confidence;
  input.relations.push_back(relation);
  return input;
}

void extraction_replays_after_reopen(const fs::path& dir) {
  int index = 0;
  for (double confidence : {1.0 / 3.0, 0.1 + 0.2, 1e-9}) {
    const auto path = dir / std::to_string(index++);
    GrapheneDB db;
    check(db.open(path, options()), "open");
    check(db.put_extraction(extraction(confidence)), "first");
    for (bool checkpoint : {false, true}) {
      if (checkpoint) check(db.compact(), "checkpoint");
      check(db.close(), "close");
      check(db.open(path, options()), "reopen");
      check(db.get_edge(0)->confidence == confidence, "confidence changed on disk");
      check(db.get_edge(0)->bond_strength == confidence, "bond strength changed on disk");
      check(db.put_extraction(extraction(confidence)), "replay");
      check(db.edge_count() == 1, "replay must not add an edge");
    }
    check(!db.put_extraction(extraction(0.75)), "a different confidence still conflicts");
  }
}

// Databases written before full precision hold six decimals.
void extraction_replays_against_six_decimal_records(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  check(db.put_extraction(extraction(0.333333)), "legacy value");
  check(db.put_extraction(extraction(1.0 / 3.0)), "retry of the unrounded value");
  check(!db.put_extraction(extraction(0.333334)), "a different value still conflicts");
}

void ids_and_snapshots_are_not_reused(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  const auto keep = put(db, "keep");
  const auto gone = put(db, "gone");
  const auto old_edge = link(db, keep, gone);
  check(db.delete_node(gone), "delete");
  const auto snapshot = db.snapshot();
  check(db.compact(), "checkpoint");
  for (int reopen = 0; reopen < 2; ++reopen) {
    check(db.close(), "close");
    check(db.open(dir, options()), "reopen");
  }
  check(db.snapshot() >= snapshot, "snapshot went backwards");
  const auto fresh = put(db, "fresh");
  check(fresh > gone, "node ID reused");
  check(link(db, keep, fresh) > old_edge, "edge ID reused");
  check(db.close(), "close");
  check(db.open(dir, options()), "final reopen");
  check(db.get_node(fresh)->content == "fresh" && !db.get_node(gone), "content after reopen");
  check(db.validate(), "validate");
}

// The manifest carries the ID bounds, so it must be durable before the WAL,
// which otherwise names those IDs, is discarded.
void wal_outlives_a_failed_manifest_write(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  put(db, "keep");
  check(db.delete_node(put(db, "gone")), "delete");
  set_environment("GRAPHENEDB_TEST_FAIL_MANIFEST_RENAME", "1");
  const auto status = db.compact();
  set_environment("GRAPHENEDB_TEST_FAIL_MANIFEST_RENAME", nullptr);
  check(!status, "checkpoint must report the manifest failure");
  check(fs::file_size(dir / "graphene.wal") > 0, "WAL discarded before the manifest was durable");
  const auto next = put(db, "after failure");
  check(db.close(), "close");
  check(db.open(dir, options()), "reopen");
  check(db.get_node(next)->content == "after failure", "write after failure survives");
}

void write_lock(const fs::path& dir, const std::string& text) {
  std::ofstream(dir / "LOCK", std::ios::trunc) << text;
}

// An owner in another PID namespace looks dead, so the PID proves nothing.
void open_database_cannot_be_opened_twice(const fs::path& dir) {
  GrapheneDB owner;
  check(owner.open(dir, options()), "open");
  write_lock(dir, "999999999\n");  // Windows refuses this write, which is fine.
  {
    GrapheneDB second;
    const auto status = second.open(dir, options());
    check(!status && status.code == ErrorCode::LockBusy, "second writer must be refused");
  }
  put(owner, "still owned");
  check(owner.close(), "close");
  check(!fs::exists(dir / "LOCK"), "LOCK removed on close");
  GrapheneDB next;
  check(next.open(dir, options()), "open after release");
  check(next.node_count() == 1, "content");
}

// After a crash the PID may belong to an unrelated live process.
void crashed_owner_is_recovered_despite_a_live_pid(const fs::path& dir) {
  fs::create_directories(dir);
  const auto crashed = std::to_string(platform::current_pid()) + "\nos-lock\n";
  write_lock(dir, crashed);
  auto strict = options();
  strict.recover_stale_lock = false;
  GrapheneDB db;
  const auto status = db.open(dir, strict);
  check(!status && status.code == ErrorCode::LockBusy, "strict mode reports the leftover lock");
  check(fs::exists(dir / "LOCK"), "strict mode keeps the leftover lock");
  check(db.open(dir, options()), "recover");
}

} // namespace

int main() {
  const auto root = fs::temp_directory_path() /
      ("graphenedb_reopen_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  const std::pair<const char*, std::function<void(const fs::path&)>> cases[] = {
      {"extraction_replays_after_reopen", extraction_replays_after_reopen},
      {"extraction_replays_against_six_decimal_records", extraction_replays_against_six_decimal_records},
      {"ids_and_snapshots_are_not_reused", ids_and_snapshots_are_not_reused},
      {"wal_outlives_a_failed_manifest_write", wal_outlives_a_failed_manifest_write},
      {"open_database_cannot_be_opened_twice", open_database_cannot_be_opened_twice},
      {"crashed_owner_is_recovered_despite_a_live_pid", crashed_owner_is_recovered_despite_a_live_pid}};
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
