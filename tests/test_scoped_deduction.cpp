#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include "graphene/relation_ontology.hpp"
#include <chrono>
#include <filesystem>
#include <limits>
#include <stdexcept>

using namespace graphene;
namespace fs = std::filesystem;
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }
static void require(bool ok) { if (!ok) throw std::runtime_error("scoped deduction invariant"); }

int main() {
  const auto path = fs::temp_directory_path() /
      ("scoped-product-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(path));
  DBOptions options;
  options.dimension = 3;
  options.fsync_on_commit = true;
  GrapheneDB db;
  check(db.open(path, options));
  ModelWorldScheduler scheduler;
  FiberBundleBuilder fibers;
  auto seed = [&](const std::string& scope, std::string out, std::vector<std::string> factors) {
    uint32_t id = 0;
    check(scheduler.add_cognitive_seed(db, {scope,out,factors}, "test", &id));
    return id;
  };
  const auto first = seed("a","p",{"x","x"});
  const auto second = seed("a","r",{"p","y"});
  require(!scheduler.add_cognitive_seed(db, {"a","p",{"x","z"}}, "test"));
  const CognitiveInputs input{{"x",-3},{"y",5}};
  CognitiveDeduction answer;
  auto ask = [&] { check(fibers.deduce_cognitive_product(db,"a","r",{input},128,&answer)); };
  auto skill = [&] {
    CognitiveSkillSelection choice;
    check(fibers.select_cognitive_skill(db,"a","r",{"x","y"},128,&choice));
    return choice.request.has_value();
  };
  ask();
  require(!answer.derived_rule && answer.values.empty());
  CognitiveReport report;
  check(scheduler.run_cognitive(db, {}, &report));
  const auto snap = db.snapshot();
  ask();
  require(answer.snapshot == snap && answer.derived_rule && answer.values == std::vector<int64_t>{45});
  require(answer.seed_ancestors == std::vector<uint32_t>({first,second}));
  require(!skill() && db.snapshot() == snap);
  const auto min = std::numeric_limits<int64_t>::min();
  check(fibers.deduce_cognitive_product(db,"a","r",
        {{{"x",1},{"y",min}},{{"x",min},{"y",0}}},128,&answer));
  require(answer.values == std::vector<int64_t>({min,0}));
  require(!fibers.deduce_cognitive_product(db,"a","r",{input,{{"x",min},{"y",1}}},128,&answer));
  require(answer.values.empty() && !answer.derived_rule && answer.seed_ancestors.empty());
  require(!fibers.deduce_cognitive_product(db,"a","r",{input},1,&answer));
  require(!fibers.deduce_cognitive_product(db,"a","r",{input,{{"x",1},{"z",1}}},128,&answer));
  require(!fibers.deduce_cognitive_product(db,"a","r",{},128,&answer));
  require(!fibers.deduce_cognitive_product(db,"a","r",std::vector<CognitiveInputs>(4097,input),128,&answer));
  check(fibers.deduce_cognitive_product(db,"b","r",{input},128,&answer));
  require(!answer.derived_rule);
  check(fibers.deduce_cognitive_product(db,"a","p",{{{"x",4}}},128,&answer));
  require(!answer.derived_rule);
  // A relation alias is not a product symbol or permission to change scope.
  auto ontology = RelationOntology::with_core_relations();
  auto inverse = ontology.resolve("caused_by");
  require(inverse && inverse->swap_endpoints && !ontology.canonicalise("caused_by"));
  // Experimental adapter only. Require explicit types before validation:
  // the generic ontology permits absent type information.
  RelationDefinition factor;
  factor.id = "has_factor";
  factor.domain_types = {"Product"};
  factor.range_types = {"Variable"};
  factor.inverse_aliases = {"factor_of"};
  require(ontology.register_relation(factor));
  auto is_factor = [&](std::string predicate, std::string from, std::string to) {
    auto resolved = ontology.resolve(predicate);
    if (!resolved || resolved->canonical_id != factor.id || from.empty() || to.empty())
      return false;
    if (resolved->swap_endpoints) std::swap(from, to);
    return ontology.validate(resolved->canonical_id, from, to).valid;
  };
  require(is_factor("has factor", "Product", "Variable"));
  require(is_factor("factor of", "Variable", "Product"));
  require(!is_factor("factor of", "Product", "Variable"));
  require(!is_factor("has_factor", "", "Variable"));
  require(!is_factor("caused_by", "Product", "Variable"));
  factor.id = "another_relation";
  require(!ontology.register_relation(factor));
  check(fibers.deduce_cognitive_product(db,"a","r",{{{"x",3},{"caused_by",4}}},128,&answer));
  require(!answer.derived_rule && db.snapshot() == snap);
  check(db.close());
  check(db.open(path, options));
  ask();
  require(answer.values.at(0) == 45 && !skill());
  auto witness = seed("b","p",{"u","u"});
  seed("b","r",{"p","v"});
  check(scheduler.run_cognitive(db, {}, &report));
  require(skill());
  check(db.delete_node(witness));
  ask();
  require(!skill() && answer.values.at(0) == 45);
  check(db.delete_node(first));
  ask();
  require(!answer.derived_rule && answer.values.empty());
  check(db.close());
  check(db.open(path, options));
  ask();
  require(!answer.derived_rule);
  // An earlier leaf now has its own definition. Do not accept it as a free input.
  seed("c","p",{"x","x"});
  seed("c","r",{"p","y"});
  check(scheduler.run_cognitive(db, {}, &report));
  seed("c","x",{"r","z"});
  check(fibers.deduce_cognitive_product(db,"c","r",{input},128,&answer));
  require(!answer.derived_rule);
  check(db.close());
  fs::remove_all(path);
}
