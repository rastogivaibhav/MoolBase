// Standalone research driver. No scoring inputs are read by the idle process.
#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <chrono>
#include <ctime>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>

using namespace graphene;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

static void check(Status s) {
  if (!s) throw std::runtime_error(s.message);
}

static void score(GrapheneDB& db) {
  FiberBundleBuilder fibers;
  std::vector<CognitiveRule> rules;
  size_t bad = 0;
  const auto snap = db.snapshot();
  check(fibers.cognitive_rules(db, snap, 256, &rules, &bad));
  if (bad || db.edge_count()) throw std::runtime_error("invalid or injected evidence");
  for (const auto& r : rules) {
    std::cout << (r.primitive ? "seed " : "derived ") << r.spec.scope << ' ' << r.spec.output;
    for (const auto& f : r.spec.factors) std::cout << ' ' << f;
    std::cout << '\n';
  }
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string scope, output, x, y;
    if (!(in >> scope >> output >> x >> y)) throw std::runtime_error("bad probe");
    CognitiveSkillSelection choice;
    check(fibers.select_cognitive_skill(db, scope, output, {x,y}, 256, &choice));
    std::cout << "answer";
    if (choice.state == CognitiveSkillSelectionState::Available && choice.request) {
      std::vector<CognitiveInputs> rows;
      int64_t a, b;
      while (in >> a >> b) rows.push_back({{x,a},{y,b}});
      CognitiveSkillResult result;
      check(fibers.execute_cognitive_skill(db, *choice.request, rows, &result));
      if (result.values.size() != rows.size()) throw std::runtime_error("short result");
      for (auto value : result.values) std::cout << ' ' << value;
    } else if (choice.state != CognitiveSkillSelectionState::Unavailable) {
      throw std::runtime_error("ambiguous probe");
    }
    std::cout << '\n';
  }
  if (db.snapshot() != snap) throw std::runtime_error("scoring mutated state");
}

int main(int argc, char** argv) try {
  if (argc != 4) throw std::invalid_argument("seed|idle|static|sync|score db seconds");
  const std::string mode = argv[1];
  const int seconds = std::stoi(argv[3]);
  if (seconds < 0 || seconds > 3600) throw std::invalid_argument("hold outside 0..3600");
  DBOptions opt;
  opt.dimension = 3;
  opt.fsync_on_commit = true;
  GrapheneDB db;
  check(db.open(argv[2], opt));
  ModelWorldScheduler scheduler;
  if (mode == "seed") {
    std::string line;
    while (std::getline(std::cin, line)) {
      CognitiveSpec spec;
      std::istringstream in(line);
      if (!(in >> spec.scope >> spec.output)) throw std::runtime_error("bad seed");
      for (std::string token; in >> token;) spec.factors.push_back(token);
      check(scheduler.add_cognitive_seed(db, spec, "sealed"));
    }
  } else if (mode == "score") {
    score(db);
  } else {
    CognitiveBackgroundOptions bg;
    bg.idle_ms = 100;
    bg.poll_ms = 10;
    bg.slice.max_records = 256;
    bg.slice.max_new_rules = 1;
    bg.slice.max_epochs = 1;
    const auto start = Clock::now();
    const auto cpu = std::clock();
    auto report = [&](const char* phase, uint64_t cycles, uint64_t pairs, uint64_t steps) {
      std::cout << phase << ' ' << std::chrono::duration_cast<std::chrono::milliseconds>(
          Clock::now() - start).count() << ' ' << (std::clock() - cpu) * 1000000.0 / CLOCKS_PER_SEC
          << ' ' << db.snapshot() << ' ' << cycles << ' ' << pairs << ' ' << steps << '\n';
    };
    if (mode == "idle") {
      check(db.start_cognition(bg));
      for (;;) {
        const auto r = db.cognition_status();
        if (r.state == CognitiveBackgroundState::Quiescent) break;
        if (r.state == CognitiveBackgroundState::Failed ||
            r.state == CognitiveBackgroundState::BudgetLimited ||
            r.cycles >= 64 || Clock::now() - start > 60s)
          throw std::runtime_error("worker failed or exhausted budget");
        std::this_thread::sleep_for(10ms);
      }
      const auto r = db.cognition_status();
      report("settled", r.cycles, r.total_pair_checks, r.total_self_play_steps);
      for (int t = 0; t < seconds;) {
        const int step = std::min(60, seconds - t);
        std::this_thread::sleep_for(std::chrono::seconds(step));
        t += step;
        const auto q = db.cognition_status();
        report("hold", q.cycles, q.total_pair_checks, q.total_self_play_steps);
        if (q.state != CognitiveBackgroundState::Quiescent) throw std::runtime_error("unexpected activity");
      }
      check(db.stop_cognition());
    } else if (mode == "sync") {
      size_t pairs = 0, steps = 0;
      for (unsigned i = 1; ; ++i) {
        if (i > 64 || Clock::now() - start > 60s) throw std::runtime_error("sync budget");
        CognitiveReport r;
        check(scheduler.run_cognitive(db, bg.slice, &r));
        pairs += r.pair_checks;
        steps += r.self_play_steps;
        if (r.quiescent) {
          report("sync", i, pairs, steps);
          break;
        }
      }
    } else if (mode == "static") {
      std::this_thread::sleep_for(std::chrono::seconds(seconds));
      report("static", 0, 0, 0);
    } else throw std::invalid_argument("unknown mode");
  }
  check(db.close());
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
