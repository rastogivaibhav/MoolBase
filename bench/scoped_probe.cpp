// Use the frozen idle probe's question format against a closed world.
#include "graphene/db.hpp"
#include "graphene/fiber_bundle.hpp"
#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace graphene;

static void check(Status status) {
  if (!status) throw std::runtime_error(status.message);
}

int main(int argc, char** argv) try {
  if (argc != 2) throw std::invalid_argument("expected a database path");
  DBOptions opt;
  opt.dimension = 3;
  opt.fsync_on_commit = true;
  GrapheneDB db;
  check(db.open(argv[1], opt));
  const auto snap = db.snapshot();
  FiberBundleBuilder fibers;
  for (std::string line; std::getline(std::cin, line);) {
    std::istringstream in(line);
    std::string scope, output, x, y;
    if (!(in >> scope >> output >> x >> y)) throw std::runtime_error("missing fields");
    std::vector<CognitiveInputs> rows;
    int64_t a, b;
    while (in >> a >> b) rows.push_back({{x,a},{y,b}});
    if (rows.size() != 32 || !in.eof()) throw std::runtime_error("expected 32 pairs");
    CognitiveDeduction result;
    const auto start = std::chrono::steady_clock::now();
    check(fibers.deduce_cognitive_product(db, scope, output, rows, 256, &result));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    if (result.snapshot != snap || db.snapshot() != snap ||
        (result.derived_rule ? result.values.size() != rows.size() || result.seed_ancestors.empty()
                             : !result.values.empty() || !result.seed_ancestors.empty()))
      throw std::runtime_error("deduction contract failure");
    std::cout << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()
              << ' ' << result.seed_ancestors.size() << " answer";
    for (auto value : result.values) std::cout << ' ' << value;
    std::cout << '\n';
  }
  check(db.close());
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
