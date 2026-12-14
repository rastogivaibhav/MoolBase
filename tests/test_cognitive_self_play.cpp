#include "graphene/db.hpp"
#include "graphene/dialectic.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace graphene;
namespace fs=std::filesystem;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
int main(){
  auto dir=fs::temp_directory_path()/("moolbase-selfplay-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    DBOptions opt;opt.dimension=3;check(db.open(dir,opt));
    ModelWorldScheduler scheduler;
    auto seed=[&](std::string scope,std::string out,std::vector<std::string> in){
      check(scheduler.add_cognitive_seed(db,{scope,out,in},"test"));
    };
    seed("lab","p",{"x","x"});seed("lab","q",{"p","y"});
    seed("lab","r",{"q","z"});seed("other","p",{"u","v"});
    std::vector<CognitiveRule> active;size_t bad=0;
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&active,&bad));
    DialecticEngine dwm(db);
    auto good=dwm.self_play(active,{"lab","q",{"x","x","y"}},4096);
    require(good.verdict==CognitiveVerdict::Equivalent&&good.rivals_tested>=2&&good.rivals_refuted==good.rivals_tested,"correct rule did not survive self play");
    require(good.first_counterexample.has_value(),"no generated witness");
    auto wrong=dwm.self_play(active,{"lab","q",{"x","y"}},4096);
    require(wrong.verdict==CognitiveVerdict::Refuted&&wrong.first_counterexample.has_value(),"incorrect multiplicity accepted");
    const auto& w=*wrong.first_counterexample;
    require(w.symbol=="x"&&w.left_exponent==2&&w.right_exponent==1,"wrong exact witness");
    auto unrelated=dwm.self_play(active,{"lab","q",{"u","v","y"}},4096);
    require(unrelated.verdict==CognitiveVerdict::Refuted,"same-name cross-scope bridge accepted");
    auto limited=dwm.self_play(active,{"lab","q",{"x","x","y"}},1);
    require(limited.verdict==CognitiveVerdict::Inconclusive&&limited.steps<=1,"budget overrun or false proof");
    CognitiveOptions tiny;tiny.max_self_play_steps=1;CognitiveReport report;
    auto snap=db.snapshot();check(scheduler.run_cognitive(db,tiny,&report));
    require(!report.quiescent&&report.added==0&&report.stop_reason=="self_play_budget"&&db.snapshot()==snap,"budget published unchallenged rule");
    check(scheduler.run_cognitive(db,{},&report));
    require(report.quiescent&&report.added==3&&report.rivals_refuted>=6&&report.reviewed_rules>=3,"native learning did not challenge and revisit rules");
    require(db.edge_count()==0,"synthetic counterexample promoted to observation");
    check(db.close());check(db.open(dir,opt));
    check(scheduler.run_cognitive(db,{},&report));
    require(report.quiescent&&report.added==0&&report.reviewed_rules==3,"restart did not review acquired rules");
    // A cyclic axiom system cannot be treated as a free-variable polynomial.
    seed("cycle","a",{"b","x"});seed("cycle","b",{"a","y"});
    seed("cycle","c",{"a","z"});
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&active,&bad));
    auto cyclic=dwm.self_play(active,{"cycle","c",{"b","x","z"}},4096);
    require(cyclic.verdict==CognitiveVerdict::Inconclusive,"cyclic proof treated as free monomial");
    snap=db.snapshot();check(scheduler.run_cognitive(db,{},&report));
    require(!report.quiescent&&report.added==0&&report.stop_reason=="self_play_inconclusive"&&db.snapshot()==snap,"cyclic conjecture published");
    check(db.close());fs::remove_all(dir);
    std::cout<<"self_play=pass exact_counterexample=pass rival_generation=pass prior_review=pass budget=pass cycle_abstention=pass restart=pass\n";
    return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
