// Contracts that must hold across close, checkpoint, reopen and a second open:
// exact numbers in any locale, never-reused IDs, equal validation on every write
// path, no writes after a damaged log, and one writer per database directory.
#include "graphene/db.hpp"
#include "graphene/platform.hpp"
#include <chrono>
#include <clocale>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <locale>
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

struct CommaDecimal : std::numpunct<char> {
  char do_decimal_point() const override { return ','; }
  char do_thousands_sep() const override { return '.'; }
  std::string do_grouping() const override { return "\3"; }
};

void check_numbers_survive(const fs::path& dir, const std::function<void()>& other_locale) {
  auto o = options();
  o.physical_lattice_primary = true;
  o.physical_lattice_radius = 40;
  GrapheneDB db;
  check(db.open(dir, o), "open");
  BatchInput batch;
  for (int i = 0; i < 1100; ++i) {  // Enough for grouped digits in versions and IDs.
    NodeInput n;
    n.content = std::to_string(i);
    n.vector = {0.1f, -1234.5f};
    batch.nodes.push_back(n);
  }
  batch.nodes[1050].lattice = LatticeCoord{3, 0, 0};
  EdgeInput edge;
  edge.from = 1050;
  edge.to = 1099;
  edge.confidence = 1.0 / 3.0;
  edge.bond_strength = 0.25;
  batch.edges.push_back(edge);
  check(db.put_batch(batch), "batch");
  const auto snapshot = db.snapshot();
  for (int round = 0; round < 3; ++round) {
    if (round == 1) check(db.compact(), "checkpoint");
    check(db.close(), "close");
    if (round == 2) other_locale();
    check(db.open(dir, o), "reopen " + std::to_string(round));
    check(db.get_node(1099)->vector == std::vector<float>({0.1f, -1234.5f}), "vector changed");
    check(db.get_edge(0)->confidence == 1.0 / 3.0, "confidence changed");
    check(db.get_edge(0)->bond_strength == 0.25, "bond strength changed");
    check(db.snapshot() == snapshot && db.next_node_id() == 1100, "counters changed");
    check(db.validate(), "validate");
  }
}

void numbers_survive_a_host_cpp_locale(const fs::path& dir) {
  const std::locale original = std::locale::global(std::locale(std::locale::classic(), new CommaDecimal));
  try {
    check_numbers_survive(dir, [&] { std::locale::global(original); });
  } catch (...) {
    std::locale::global(original);
    throw;
  }
}

void numbers_survive_a_host_c_locale(const fs::path& dir) {
  const std::string original = std::setlocale(LC_NUMERIC, nullptr);
  const char* found = nullptr;
  for (const char* name : {"de-DE", "de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8"})
    if (!found) found = std::setlocale(LC_NUMERIC, name);
  if (!found) {
    std::cout << "SKIP no decimal-comma C locale installed\n";
    return;
  }
  try {
    check(std::to_string(0.5).find(',') != std::string::npos, "locale must use a decimal comma");
    check_numbers_survive(dir, [&] { std::setlocale(LC_NUMERIC, original.c_str()); });
  } catch (...) {
    std::setlocale(LC_NUMERIC, original.c_str());
    throw;
  }
}

// Earlier versions wrote edge numbers with the host's decimal separator.
void decimal_comma_records_still_open(const fs::path& dir) {
  fs::create_directories(dir);
  std::ofstream data(dir / "graphene.data", std::ios::binary);
  const std::string live = std::to_string(kInfVersion);
  for (const std::string& payload : {
           "DATA_NODE\t0\t1\t" + live + "\t0\t0\t0\t0\t0\t61\t1,0\t",
           "DATA_NODE\t1\t2\t" + live + "\t0\t0\t0\t0\t0\t62\t1,0\t",
           "DATA_EDGE\t0\t0\t1\t0\t4\t0,333333\t3\t" + live + "\t0\t0\t0\t0,250000\t"}) {
    uint64_t checksum = 1469598103934665603ull;
    for (unsigned char ch : payload) checksum = (checksum ^ ch) * 1099511628211ull;
    data << payload.size() << '|' << checksum << '|' << payload << '\n';
  }
  data.close();
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  check(db.get_edge(0)->confidence == 0.333333, "confidence");
  check(db.get_edge(0)->bond_strength == 0.25, "bond strength");
}

void every_write_path_validates_lattice_bonds_alike(const fs::path& dir) {
  GrapheneDB db;
  check(db.open(dir, options()), "open");
  BatchInput nodes;
  for (int q : {0, 1}) {
    NodeInput n;
    n.content = "n" + std::to_string(q);
    n.vector = {1.0f, 0.5f};
    n.lattice = LatticeCoord{q, 0, 0};
    nodes.nodes.push_back(n);
  }
  check(db.put_batch(nodes), "nodes");
  for (auto coupling : {LayerCoupling::None, LayerCoupling::SameLayer, LayerCoupling::VanDerWaals,
                        LayerCoupling::BernalStacked, LayerCoupling::Twisted, LayerCoupling::Synthetic}) {
    const bool valid = coupling == LayerCoupling::None || coupling == LayerCoupling::SameLayer;
    const auto label = "coupling " + std::to_string(static_cast<int>(coupling));
    EdgeInput edge;
    edge.from = 0;
    edge.to = 1;
    edge.bond_type = BondType::Sigma;
    edge.layer_coupling = coupling;
    BatchInput batch;
    batch.edges.push_back(edge);
    auto extracted = extraction(0.5);
    extracted.source_id = label;
    extracted.nodes[0].lattice = LatticeCoord{10 + 2 * static_cast<int>(coupling), 0, 0};
    extracted.nodes[1].lattice = LatticeCoord{11 + 2 * static_cast<int>(coupling), 0, 0};
    extracted.relations[0].bond_type = BondType::Sigma;
    extracted.relations[0].layer_coupling = coupling;
    check(static_cast<bool>(db.put_edge(edge)) == valid, "put_edge " + label);
    check(static_cast<bool>(db.put_batch(batch)) == valid, "put_batch " + label);
    check(static_cast<bool>(db.put_extraction(extracted)) == valid, "put_extraction " + label);
  }
  check(db.validate(), "validate");
}

// If a failed append cannot be removed, the log ends in bytes nobody
// acknowledged. Appending after them could change what replay means.
void portable_line_endings(const fs::path& dir) {
  auto read = [](const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    check(in.good(), "read fixture");
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  auto replace = [](const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << bytes;
    out.close();
    check(out.good(), "write fixture");
  };
  GrapheneDB db;
  check(db.open(dir, options()), "create");
  auto first = put(db, "one\r\ntwo\nthree");
  auto second = put(db, "two");
  auto edge = link(db, first, second);
  check(db.compact(), "checkpoint");
  auto tail = put(db, "wal");
  check(db.close(), "close");
  for (const auto* name : {"MANIFEST", "graphene.data"}) {
    auto raw = read(dir / name);
    check(!raw.empty() && raw.find('\r') == std::string::npos, "canonical LF");
    std::string legacy;
    for (char c : raw) {
      if (c == '\n') legacy += '\r';
      legacy += c;
    }
    replace(dir / name, legacy);
  }
  check(db.open(dir, options()), "open legacy CRLF manifest and checkpoint");
  check(db.get_node(first).value().content == "one\r\ntwo\nthree", "literal newlines");
  check(db.get_edge(edge).value().to == second, "checkpoint edge");
  check(db.get_node(tail).value().content == "wal", "recover WAL");
  check(db.validate(), "validate");
  check(db.close(), "close normalized");
  auto manifest = read(dir / "MANIFEST");
  check(manifest.find('\r') == std::string::npos, "canonical rewrite");
  manifest.at(manifest.find("dimension=") + 10) = '3';
  replace(dir / "MANIFEST", manifest);
  auto status = db.open(dir, options());
  check(status.code == ErrorCode::DataCorrupt && status.message.find("checksum") != std::string::npos,
        "changed field must still fail checksum validation");
}

void writes_stop_after_a_failed_log_rollback(const fs::path& dir) {
  for (bool checkpoint : {true, false}) {
    const auto path = dir / (checkpoint ? "checkpoint" : "reopen");
    GrapheneDB db;
    check(db.open(path, options()), "open");
    const auto before = put(db, "before");
    NodeInput n;
    n.content = "refused";
    n.vector = {1.0f, 0.5f};
    set_environment("GRAPHENEDB_TEST_FAIL_WAL_FSYNC", "1");
    set_environment("GRAPHENEDB_TEST_FAIL_WAL_ROLLBACK", "1");
    const auto failed = db.put_node(n);
    set_environment("GRAPHENEDB_TEST_FAIL_WAL_FSYNC", nullptr);
    set_environment("GRAPHENEDB_TEST_FAIL_WAL_ROLLBACK", nullptr);
    check(!failed, "the injected failure is reported");
    const auto size = fs::file_size(path / "graphene.wal");
    check(!db.put_node(n) && !db.delete_node(before), "later writes are refused");
    check(fs::file_size(path / "graphene.wal") == size, "nothing is appended");
    std::string report;
    check(db.inspect(&report), "inspect");
    check(report.find("maintenance_required=true") != std::string::npos, "inspect reports it");
    check(db.get_node(before)->content == "before", "reads continue");
    if (checkpoint) {
      check(db.compact(), "a checkpoint replaces the damaged log");
      check(db.node_count() == 1, "the failed write is not in the checkpoint");
    } else {
      check(db.close(), "close");
      check(db.open(path, options()), "reopen");
    }
    const auto after = put(db, "after");
    check(db.close(), "close");
    check(db.open(path, options()), "final reopen");
    check(db.get_node(after)->content == "after" && db.get_node(before)->content == "before", "content");
    check(db.validate(), "validate");
  }
}

} // namespace

int main() {
  const auto root = fs::temp_directory_path() /
      ("graphenedb_reopen_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  const std::pair<const char*, std::function<void(const fs::path&)>> cases[] = {
      {"portable_line_endings", portable_line_endings},
      {"extraction_replays_after_reopen", extraction_replays_after_reopen},
      {"extraction_replays_against_six_decimal_records", extraction_replays_against_six_decimal_records},
      {"ids_and_snapshots_are_not_reused", ids_and_snapshots_are_not_reused},
      {"wal_outlives_a_failed_manifest_write", wal_outlives_a_failed_manifest_write},
      {"open_database_cannot_be_opened_twice", open_database_cannot_be_opened_twice},
      {"crashed_owner_is_recovered_despite_a_live_pid", crashed_owner_is_recovered_despite_a_live_pid},
      {"numbers_survive_a_host_cpp_locale", numbers_survive_a_host_cpp_locale},
      {"numbers_survive_a_host_c_locale", numbers_survive_a_host_c_locale},
      {"decimal_comma_records_still_open", decimal_comma_records_still_open},
      {"every_write_path_validates_lattice_bonds_alike", every_write_path_validates_lattice_bonds_alike},
      {"writes_stop_after_a_failed_log_rollback", writes_stop_after_a_failed_log_rollback}};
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
