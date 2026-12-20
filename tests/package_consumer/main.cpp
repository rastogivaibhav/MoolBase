#include "graphene/dialectic.hpp"
#include "graphene/hyperedge.hpp"
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/model_world.hpp"
#endif
#include <cstdlib>
#include <filesystem>
#include <iostream>

using namespace graphene;
namespace fs = std::filesystem;

static void require(Status st, const char* what) {
  if (!st) {
    std::cerr << what << ": " << st.message << "\n";
    std::abort();
  }
}

int main() {
  fs::path dir = fs::temp_directory_path() / "graphenedb_package_consumer_smoke";
  fs::remove_all(dir);

  DBOptions opt;
  opt.dimension = 3;
  opt.require_lattice = true;
  opt.tuning.enable_lattice_retrieval = true;

  GrapheneDB db;
  require(db.open(dir, opt), "open");

  ExtractionInput input;
  input.source_id = "package-consumer";
  input.signature = signature_for(1, 2);
  input.incident = 12;

  ExtractionNode root;
  root.external_id = "root";
  root.content = "installed package root";
  root.vector = {0.1f, 0.2f, 0.3f};
  root.role = ExtractionRole::Root;
  input.nodes.push_back(root);

  ExtractionNode child;
  child.external_id = "child";
  child.content = "installed package child";
  child.vector = {0.11f, 0.21f, 0.31f};
  child.role = ExtractionRole::Symptom;
  input.nodes.push_back(child);

  ExtractionRelation rel;
  rel.from_external_id = "root";
  rel.to_external_id = "child";
  rel.role = EdgeRole::Supports;
  input.relations.push_back(rel);

  ExtractionResult result;
  require(db.put_extraction(input, &result), "put_extraction");
  if (result.inserted_node_ids.size() != 2 || result.inserted_edge_ids.size() != 1) {
    std::cerr << "unexpected extraction result\n";
    return 2;
  }
  DialecticOptions dialectic_options;
  dialectic_options.mode = QueryMode::Empirical;
  dialectic_options.semantic_candidates = 2;
  dialectic_options.max_opposition_rounds = 0;
  auto dialectic = DialecticEngine(db).reason(
      child.vector, input.signature, dialectic_options);
  if (!dialectic.synthesis.has_answer ||
      dialectic.synthesis.primary_node != result.external_to_node_id.at("root") ||
      dialectic.durable_writes) {
    std::cerr << "unexpected dialectic result\n";
    return 3;
  }
  require(db.validate(), "validate");
  require(db.close(), "close");

#ifdef GRAPHENEDB_ENABLE_COGNITION
  // Exercise the installed cognitive library, not a source-tree test binary.
  fs::remove_all(dir);
  DBOptions cognitive_opt;
  cognitive_opt.dimension = 3;
  require(db.open(dir, cognitive_opt), "open cognitive database");
  ModelWorldScheduler scheduler;
  FiberBundleBuilder fibers;
  uint32_t witness = 0;
  require(scheduler.add_cognitive_seed(db, {"alpha","p",{"x","x"}}, "package", &witness), "seed");
  require(scheduler.add_cognitive_seed(db, {"alpha","r",{"p","y"}}, "package"), "seed");
  require(scheduler.add_cognitive_seed(db, {"beta","p",{"x","x"}}, "package"), "seed");
  require(scheduler.add_cognitive_seed(db, {"beta","r",{"p","y"}}, "package"), "seed");
  CognitiveReport learning;
  require(scheduler.run_cognitive(db, {}, &learning), "learn");
  if (!learning.quiescent || learning.added != 2 || learning.abstractions_added != 1) return 4;
  require(db.close(), "close cognitive database");
  require(db.open(dir, cognitive_opt), "reopen cognitive database");
  CognitiveSkillSelection selected;
  require(fibers.select_cognitive_skill(db, "beta", "r", {"x","y"}, 128, &selected), "select");
  if (selected.state != CognitiveSkillSelectionState::Available || !selected.request) return 5;
  uint32_t grant = 0;
  require(scheduler.grant_cognitive_skill(db, "installed-consumer", *selected.request, &grant), "grant");
  CognitiveSharedResult skill;
  require(fibers.execute_shared_skill(db, "installed-consumer", grant, {{{"x",3},{"y",4}}}, &skill), "execute");
  if (skill.skill.values != std::vector<int64_t>{36}) return 6;
  if (fibers.execute_shared_skill(db, "unknown", grant, {{{"x",3},{"y",4}}}, &skill)) return 7;
  require(db.delete_node(witness), "retire witness");
  if (fibers.execute_shared_skill(db, "installed-consumer", grant, {{{"x",3},{"y",4}}}, &skill)) return 8;
  require(db.close(), "close cognitive database");
  fs::remove_all(dir);
  std::cout << "graphenedb_cognitive_package_consumer_passed=true\n";
#endif
  std::cout << "graphenedb_package_consumer_passed=true\n";
  return 0;
}
