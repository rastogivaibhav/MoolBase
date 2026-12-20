// One process per engine and phase. The writer deliberately skips destructors.
#include "graphene/db.hpp"
#include "rc5_metrics.hpp"
#include <sqlite3.h>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace graphene;
using Clock = std::chrono::steady_clock;
constexpr unsigned dim = 384, batch = 100;

void require(bool ok, const char* msg) {
  if (!ok) throw std::runtime_error(msg);
}
void check(Status s) {
  if (!s) throw std::runtime_error(s.message);
}
NodeInput record(unsigned i) {
  NodeInput n;
  n.content = "incident-" + std::to_string(i);
  n.vector = rc5::vec(dim, i, i % 6);
  return n;
}

struct Mool {
  GrapheneDB db;
  void open(const fs::path& dir) {
    DBOptions o;
    o.dimension = dim;
    o.fsync_on_commit = true;
    o.wal_rotate_bytes = 0;
    check(db.open(dir, o));
  }
  void write(const BatchInput& b, unsigned first) {
    BatchResult result;
    check(db.put_batch(b, &result));
    require(result.node_ids.size() == b.nodes.size(), "incomplete commit");
    for (auto id : result.node_ids) require(id == first++, "unexpected node ID");
  }
  auto read(unsigned id) { return db.get_node(id); }
  void verify(unsigned live) {
    require(db.node_count() == live, "wrong live count");
    check(db.validate());
    check(db.close());
  }
};

struct SQLite {
  sqlite3* db = nullptr;
  sqlite3_stmt *insert = nullptr, *erase = nullptr, *lookup = nullptr;
  ~SQLite() {
    sqlite3_finalize(insert);
    sqlite3_finalize(erase);
    sqlite3_finalize(lookup);
    sqlite3_close(db);
  }
  void ok(int code) {
    if (code != SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db));
  }
  void exec(const char* sql) { ok(sqlite3_exec(db, sql, nullptr, nullptr, nullptr)); }
  sqlite3_stmt* prepare(const char* sql) {
    sqlite3_stmt* stmt = nullptr;
    ok(sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr));
    return stmt;
  }
  std::string scalar(const char* sql) {
    auto stmt = prepare(sql);
    require(sqlite3_step(stmt) == SQLITE_ROW, "missing SQL result");
    std::string value(reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0)));
    ok(sqlite3_finalize(stmt));
    return value;
  }
  void open(const fs::path& dir) {
    ok(sqlite3_open((dir / "bench.sqlite").string().c_str(), &db));
    require(scalar("PRAGMA journal_mode=WAL") == "wal", "WAL unavailable");
    exec("PRAGMA synchronous=FULL; PRAGMA wal_autocheckpoint=0; PRAGMA cache_size=-524288");
    require(scalar("PRAGMA synchronous") == "2", "FULL unavailable");
    exec("CREATE TABLE IF NOT EXISTS records(id INTEGER PRIMARY KEY, content TEXT, v BLOB)");
    insert = prepare("INSERT INTO records VALUES (?,?,?)");
    erase = prepare("DELETE FROM records WHERE id=?");
    lookup = prepare("SELECT content,v FROM records WHERE id=?");
  }
  void apply(sqlite3_stmt* stmt) {
    const int result = sqlite3_step(stmt);
    require(result == SQLITE_DONE && sqlite3_changes(db) == 1, sqlite3_errmsg(db));
    ok(sqlite3_reset(stmt));
    ok(sqlite3_clear_bindings(stmt));
  }
  void write(const BatchInput& b, unsigned first) {
    exec("BEGIN IMMEDIATE");
    for (auto id : b.delete_node_ids) {
      ok(sqlite3_bind_int64(erase, 1, id));
      apply(erase);
    }
    for (const auto& n : b.nodes) {
      ok(sqlite3_bind_int64(insert, 1, first++));
      ok(sqlite3_bind_text(insert, 2, n.content.c_str(), -1, SQLITE_STATIC));
      ok(sqlite3_bind_blob(insert, 3, n.vector.data(), dim * sizeof(float), SQLITE_STATIC));
      apply(insert);
    }
    exec("COMMIT");
  }
  std::optional<NodeInput> read(unsigned id) {
    ok(sqlite3_bind_int64(lookup, 1, id));
    const int rc = sqlite3_step(lookup);
    std::optional<NodeInput> n;
    if (rc == SQLITE_ROW) {
      n.emplace();
      n->content = reinterpret_cast<const char*>(sqlite3_column_text(lookup, 0));
      require(sqlite3_column_bytes(lookup, 1) == dim * sizeof(float), "bad vector length");
      n->vector.resize(dim);
      std::memcpy(n->vector.data(), sqlite3_column_blob(lookup, 1), dim * sizeof(float));
    } else require(rc == SQLITE_DONE, "read failed");
    ok(sqlite3_reset(lookup));
    return n;
  }
  void verify(unsigned live) {
    require(scalar("SELECT count(*) FROM records") == std::to_string(live), "wrong live count");
    require(scalar("PRAGMA integrity_check") == "ok", "SQLite integrity error");
  }
};

double micros(Clock::time_point start) {
  return std::chrono::duration<double, std::micro>(Clock::now() - start).count();
}
void report(const char* name, const std::vector<double>& us, unsigned rows = 1) {
  double total = std::accumulate(us.begin(), us.end(), 0.0);
  std::cout << '"' << name << "\":{\"samples\":" << us.size()
            << ",\"rows_s\":" << rows * us.size() * 1e6 / total
            << ",\"p50_us\":" << rc5::percentile(us, 50)
            << ",\"p95_us\":" << rc5::percentile(us, 95)
            << ",\"p99_us\":" << rc5::percentile(us, 99) << "},";
}

template<class Engine>
void run(const fs::path& dir, unsigned count, unsigned seed, bool recover) {
  std::vector<unsigned> ids(count);
  std::iota(ids.begin(), ids.end(), 0);
  std::shuffle(ids.begin(), ids.end(), std::mt19937(seed));
  const unsigned changes = count / 100;
  Engine engine;
  auto start = Clock::now();
  engine.open(dir);
  auto opened = micros(start);
  std::cout << std::setprecision(10) << "{";
  if (recover) {
    start = Clock::now();
    auto first = engine.read(ids.back());
    const auto ready = opened + micros(start);
    require(first && first->vector == record(ids.back()).vector, "first read failed");
    std::vector<bool> live(count + changes, true);
    for (unsigned i = 0; i < 2 * changes; ++i) live[ids[i]] = false;
    for (unsigned id = 0; id < live.size(); ++id) {
      auto n = engine.read(id);
      require(bool(n) == live[id], "visibility mismatch");
      if (n) {
        auto expected = record(id);
        require(n->content == expected.content && n->vector == expected.vector, "payload mismatch");
      }
    }
    engine.verify(count - changes);
    std::cout << "\"ready_ms\":" << ready / 1000 << ",\"verified_ids\":" << live.size() << "}\n";
    return;
  }

  std::vector<double> samples;
  for (unsigned i = 0; i < count; i += batch) {
    BatchInput b;
    for (unsigned j = 0; j < batch; ++j) b.nodes.push_back(record(i + j));
    start = Clock::now();
    engine.write(b, i);
    samples.push_back(micros(start));
  }
  report("insert", samples, batch);
  samples.clear();
  for (unsigned i = 0; i < count / 10; ++i) {
    const unsigned id = ids[i];
    start = Clock::now();
    auto n = engine.read(id);
    samples.push_back(micros(start));
    auto expected = record(id);
    require(n && n->content == expected.content && n->vector == expected.vector, "read mismatch");
  }
  report("read", samples);
  for (bool replace : {true, false}) {
    samples.clear();
    for (unsigned i = 0; i < changes; ++i) {
      BatchInput b;
      b.delete_node_ids.push_back(ids[i + (replace ? 0 : changes)]);
      if (replace) b.nodes.push_back(record(count + i));
      start = Clock::now();
      engine.write(b, count + i);
      samples.push_back(micros(start));
    }
    report(replace ? "replace" : "delete", samples);
  }
  std::cout << "\"commits\":" << count / batch + 2 * changes << "}\n" << std::flush;
  std::_Exit(0);  // Leave WAL and stale lock for the independent recovery process.
}

int main(int argc, char** argv) try {
  require(argc == 6, "engine directory count seed write|recover");
  const auto count = std::stoul(argv[3]);
  const auto seed = std::stoul(argv[4]);
  require(count >= 1000 && count <= 100000 && count % batch == 0, "invalid count");
  const bool recover = std::string(argv[5]) == "recover";
  require(recover || std::string(argv[5]) == "write", "invalid phase");
  require(recover ? fs::is_directory(argv[2]) : fs::create_directory(argv[2]), "invalid directory");
  if (std::string(argv[1]) == "sqlite") run<SQLite>(argv[2], count, seed, recover);
  else if (std::string(argv[1]) == "moolbase") run<Mool>(argv[2], count, seed, recover);
  else throw std::runtime_error("unknown engine");
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
