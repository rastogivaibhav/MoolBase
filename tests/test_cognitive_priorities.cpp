#include "graphene/db.hpp"
#include "graphene/hypokosh.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <tuple>
using namespace graphene;
namespace fs=std::filesystem;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
using Key=std::tuple<std::string,std::string,std::vector<std::string>>;
static Key key(const CognitiveSpec& s){return {s.scope,s.output,s.factors};}
static std::set<Key> reference(const std::vector<CognitiveRule>& rules){
  std::set<Key> known,out;
  for(const auto& r:rules)known.insert(key(r.spec));
  for(const auto& a:rules)for(const auto& b:rules){
    if(a.id==b.id||a.spec.scope!=b.spec.scope)continue;
    auto next=a.spec;auto it=std::find(next.factors.begin(),next.factors.end(),b.spec.output);
    if(it==next.factors.end())continue;
    next.factors.erase(it);next.factors.insert(next.factors.end(),b.spec.factors.begin(),b.spec.factors.end());
    std::sort(next.factors.begin(),next.factors.end());
    if(next.factors.size()>16||std::count(next.factors.begin(),next.factors.end(),next.output)||known.count(key(next)))continue;
    out.insert(key(next));
  }
  return out;
}
int main(){
  auto dir=fs::temp_directory_path()/("moolbase-priorities-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    DBOptions opt;opt.dimension=3;check(db.open(dir,opt));
    ModelWorldScheduler scheduler;
    auto seed=[&](std::string scope,std::string out,std::vector<std::string> in,std::string domain){
      check(scheduler.add_cognitive_seed(db,{scope,out,in},domain));
    };
    seed("lab","low1",{"a","b"},"one");
    seed("lab","low2",{"low1","c"},"one");
    for(int i=0;i<40;++i)seed("lab","decoy"+std::to_string(i),{"u","v"},"noise");
    seed("lab","high1",{"x","y"},"electrical");
    seed("lab","high2",{"high1","z"},"computing");
    seed("lab","high3",{"high2","p"},"thermal");
    seed("lab","high4",{"high2","q"},"chemistry");
    seed("lab","high5",{"high2","r"},"thermal");
    seed("other","high1",{"wrong","asset"},"noise");
    std::vector<CognitiveRule> rules;size_t invalid=0;
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&rules,&invalid));
    require(rules.size()==48&&invalid==0,"fixture");
    HypoKoshEngine engine(db);
    auto all=engine.propose_compositions(rules,1000,1000,16);
    std::set<Key> got;for(auto& c:all.candidates)got.insert(key(c.spec));
    require(got==reference(rules)&&got.size()==5,"indexed enumeration differs from exhaustive reference");
    require(all.pair_checks==5&&!all.pair_budget_exhausted,"incompatible pairs were scanned");
    auto best=engine.propose_compositions(rules,1000,1,16);
    require(best.candidates.size()==1&&best.proposal_budget_exhausted,"top-k budget");
    const auto& choice=best.candidates.front();
    require(choice.spec.output=="high2"&&choice.priority.downstream_outputs==3&&
            choice.priority.seed_ancestors==2&&choice.priority.seed_domains==2,"did not prioritize reusable cross-domain bridge");
    std::reverse(rules.begin(),rules.end());
    auto reversed=engine.propose_compositions(rules,1000,1,16);
    require(key(reversed.candidates.front().spec)==key(choice.spec),"input order changed priority");
    auto before=db.snapshot();
    CognitiveOptions limited;limited.max_pair_checks=4;CognitiveReport r;
    check(scheduler.run_cognitive(db,limited,&r));
    require(r.stop_reason=="pair_budget"&&!r.quiescent&&!r.priority_scan_complete&&r.added==0&&db.snapshot()==before,"incomplete scan published or reported quiescence");
    CognitiveOptions one;one.max_new_rules=1;
    check(scheduler.run_cognitive(db,one,&r));
    require(r.added==1&&r.first_selected&&r.first_selected->spec.output=="high2"&&r.priority_scan_complete,"scheduler ignored priority");
    check(db.close());check(db.open(dir,opt));
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&rules,&invalid));
    require(rules.size()==49&&invalid==0,"priority publication not durable");
    check(scheduler.run_cognitive(db,{},&r));
    require(r.quiescent&&r.added>0,"bounded priorities prevented eventual closure");
    check(db.close());fs::remove_all(dir);
    std::cout<<"indexed_pairs=5 exhaustive_pairs=2304 top_goal=high2 downstream=3 domains=2 order_invariant=pass budget=pass closure=pass\n";
    return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
