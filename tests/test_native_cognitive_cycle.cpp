#include "graphene/cognitive.hpp"
#include "graphene/model_world.hpp"
#include "graphene/hypokosh.hpp"
#include "graphene/dialectic.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace graphene;
namespace fs = std::filesystem;
static void require(bool ok, const char* msg) { if (!ok) throw std::runtime_error(msg); }
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }

int main() {
  auto dir = fs::temp_directory_path() / ("moolbase-cognition-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try {
    DBOptions opt; opt.dimension = 3;
    check(db.open(dir, opt));
    ModelWorldScheduler scheduler;
    auto seed = [&](std::string out, std::vector<std::string> in, std::string domain) {
      uint32_t id = UINT32_MAX;
      check(scheduler.add_cognitive_seed(db, {"rack-v1", std::move(out), std::move(in)}, std::move(domain), &id));
      return id;
    };
    const auto power = seed("rack.power:W", {"rack.voltage:V","rack.current:A"}, "electrical");
    seed("rack.energy:J", {"rack.power:W","rack.time:s"}, "computing");
    seed("rack.heat:J", {"rack.energy:J","rack.fraction:one"}, "chemistry");
    seed("rack.rise:K", {"rack.heat:J","rack.inverse_capacity:K_per_J"}, "thermal");
    seed("motor.power:W", {"motor.torque:Nm","motor.rate:per_s"}, "mechanical");
    seed("other.power:W", {"other.voltage:V","other.current:A"}, "electrical");
    const auto observations = db.node_count();
    require(observations == 6, "seed count");
    require(!scheduler.add_cognitive_seed(db, {"rack-v1","rack.bad:W",{"rack.bad:W"}}, "bad"), "direct self cycle accepted");
    require(!scheduler.add_cognitive_seed(db, {"rack-v1","rack.power:W",{"other.voltage:V","other.current:A"}}, "bad"), "conflicting seed accepted");
    // Candidate generation and independent challenge can be exercised without writes.
    std::vector<CognitiveRule> active;
    size_t invalid = 0;
    check(FiberBundleBuilder().cognitive_rules(db, db.snapshot(), 128, &active, &invalid));
    require(active.size() == 6 && invalid == 0, "initial active rules");
    auto consumer = *std::find_if(active.begin(),active.end(),[](const auto& r){return r.spec.output=="rack.energy:J";});
    auto producer = *std::find_if(active.begin(),active.end(),[&](const auto& r){return r.id==power;});
    auto candidate = consumer.spec;
    candidate.factors = {"rack.current:A","rack.time:s","rack.voltage:V"};
    require(DialecticEngine(db).challenge_composition(consumer, producer, candidate).accepted, "valid substitution rejected");
    candidate.factors = {"other.current:A","rack.time:s","rack.voltage:V"};
    require(!DialecticEngine(db).challenge_composition(consumer, producer, candidate).accepted, "invalid substitution accepted");
    CognitiveOptions tiny; tiny.max_pair_checks = 1;
    CognitiveReport limited;
    check(scheduler.run_cognitive(db, tiny, &limited));
    require(!limited.quiescent && limited.stop_reason == "pair_budget", "false quiescence on exhausted budget");
    CognitiveReport report;
    check(scheduler.run_cognitive(db, {}, &report));
    require(report.quiescent && report.added == 6 && report.challenged >= 6, "autonomous closure failed");
    require(db.edge_count() == 0, "invented empirical evidence");
    check(FiberBundleBuilder().cognitive_rules(db, db.snapshot(), 128, &active, &invalid));
    const auto final = std::find_if(active.begin(),active.end(),[](const auto& r) {
      return r.spec.output=="rack.rise:K" && r.spec.factors.size()==5;
    });
    require(final != active.end() && final->seed_ancestors.size()==4, "four-domain derivation absent");
    require(final->spec.factors == std::vector<std::string>{"rack.current:A","rack.fraction:one","rack.inverse_capacity:K_per_J","rack.time:s","rack.voltage:V"}, "unexpected expression");
    const auto final_id = final->id;
    // No input examples were stored. Exact held-out integer evaluations.
    for (int v=1;v<=7;++v) for(int i=1;i<=5;++i) for(int t=1;t<=4;++t) {
      std::map<std::string,long long> x{{"rack.current:A",i},{"rack.fraction:one",2},{"rack.inverse_capacity:K_per_J",3},{"rack.time:s",t},{"rack.voltage:V",v}};
      long long compiled=1;
      for (const auto& f:final->spec.factors) compiled*=x.at(f);
      require(compiled==((v*i)*t)*2*3,"held-out composition");
    }
    check(db.close()); check(db.open(dir,opt));
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&active,&invalid));
    require(active.size()==12 && invalid==0, "restart lost rules");
    CognitiveReport again;
    check(scheduler.run_cognitive(db,{},&again));
    require(again.quiescent && again.added==0, "duplicate or nonterminating learning");
    // Retirement invalidates every downstream proof, even after reopen.
    check(db.delete_node(power));
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&active,&invalid));
    require(std::none_of(active.begin(),active.end(),[&](const auto& r){return r.id==final_id;}), "retired dependency reused");
    require(invalid>=3,"missing dependent invalidation");
    check(db.close()); check(db.open(dir,opt));
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&active,&invalid));
    require(std::none_of(active.begin(),active.end(),[&](const auto& r){return r.id==final_id;}), "stale proof recovered");
    check(db.close()); fs::remove_all(dir);
    std::cout << "cognitive_rules=6 heldout=140 restart=pass retirement=pass\n";
    return 0;
  } catch(const std::exception& e) {
    std::cerr << e.what() << '\n'; db.close(); fs::remove_all(dir); return 1;
  }
}
