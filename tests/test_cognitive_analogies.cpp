#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace graphene;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
static void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
int main(){
 auto dir=fs::temp_directory_path()/("moolbase-relations-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 GrapheneDB db;
 try{
  DBOptions o;o.dimension=3;check(db.open(dir,o));ModelWorldScheduler host;FiberBundleBuilder fibers;
  auto seed=[&](std::string s,std::string y,std::vector<std::string> x){uint32_t id=0;check(host.add_cognitive_seed(db,{s,y,x},"test",&id));return id;};
  auto base=seed("alpha","j",{"f","f"});seed("alpha","k",{"j","g"});seed("alpha","l",{"k","h"});
  // Names and insertion order intentionally unrelated to alpha.
  seed("beta","u",{"w","a"});seed("beta","w",{"c","b"});seed("beta","c",{"d","d"});
  seed("decoy","j",{"f","g"});seed("decoy","k",{"j","f"});seed("decoy","l",{"k","h"});
  seed("sym1","out",{"x","y"});seed("sym2","r",{"a","b"});
  CognitiveOptions opt;CognitiveReport cr;check(host.run_cognitive(db,opt,&cr));require(cr.quiescent,"ordinary closure");
  std::vector<CognitiveAnalogy> maps;size_t invalid=0;
  check(fibers.cognitive_analogies(db,db.snapshot(),128,1000000,&maps,&invalid));
  require(maps.empty(),"opt-in not respected");
  opt.discover_analogies=true;opt.max_analogy_checks=1;
  auto snap=db.snapshot();check(host.run_cognitive(db,opt,&cr));
  require(!cr.quiescent&&cr.stop_reason=="analogy_budget"&&db.snapshot()==snap,"incomplete search promoted mapping");
  CognitiveBackgroundOptions bg;bg.idle_ms=20;bg.poll_ms=5;bg.slice.discover_analogies=true;
  check(db.start_cognition(bg));
  auto end=std::chrono::steady_clock::now()+10s;
  while(db.cognition_status().state!=CognitiveBackgroundState::Quiescent){
   require(std::chrono::steady_clock::now()<end,"background deadline");std::this_thread::sleep_for(5ms);
  }
  auto report=db.cognition_status();require(report.total_analogies_added==1,"expected exactly one mapping");
  require(report.last_cycle.analogy_ambiguous>=1&&report.last_cycle.analogy_refuted>=1,"negative controls not exercised");
  check(db.stop_cognition());
  check(fibers.cognitive_analogies(db,db.snapshot(),128,1000000,&maps,&invalid));
  require(maps.size()==1&&invalid==0,"wrong mapping count");
  const auto a=maps.front();
  require(a.source_scope=="alpha"&&a.target_scope=="beta","scope mismatch");
  const std::map<std::string,std::string> expected{{"f","d"},{"g","b"},{"h","a"},{"j","c"},{"k","w"},{"l","u"}};
  require(a.mapping==expected,"incorrect discovered mapping");
  require(a.seed_ids.size()==6&&db.edge_count()==0,"missing lineage or invented facts");
  check(db.close());check(db.open(dir,o));
  check(fibers.cognitive_analogies(db,db.snapshot(),128,1000000,&maps,&invalid));
  require(maps.size()==1&&maps[0].id==a.id&&maps[0].mapping==expected,"restart");
  // Transfer a known source formula by the mapping, then independently
  // verify it against local beta axioms. No cross-scope fact is created.
  std::vector<CognitiveRule> rules;check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&invalid));
  CognitiveSpec local{"beta",a.mapping.at("l"),{a.mapping.at("f"),a.mapping.at("f"),a.mapping.at("g"),a.mapping.at("h")}};
  std::sort(local.factors.begin(),local.factors.end());
  auto verified=DialecticEngine(db).self_play(rules,local,100000);
  require(verified.verdict==CognitiveVerdict::Equivalent,"transferred formula failed local verification");
  auto n=db.get_node(a.id).value();NodeInput fake;fake.content=n.content;fake.vector=n.vector;fake.metadata=n.metadata;
  fake.metadata["cognition.mapping"]="f d g a h b j c k w l u";require(!db.put_node(fake),"reserved record accepted");
  check(fibers.cognitive_analogies(db,db.snapshot(),128,1000000,&maps,&invalid));
  require(maps.size()==1&&invalid==0,"forged mapping accepted");
  check(db.delete_node(base));check(fibers.cognitive_analogies(db,db.snapshot(),128,1000000,&maps,&invalid));
  require(maps.empty()&&invalid==1,"retired mapping remained active");
  check(db.close());check(db.open(dir,o));
  check(fibers.cognitive_analogies(db,db.snapshot(),128,1000000,&maps,&invalid));
  require(maps.empty(),"retired mapping recovered");
  check(db.close());fs::remove_all(dir);
  std::cout<<"mapping=6/6 unique=pass ambiguity=pass decoy=pass budget=pass local_transfer=pass forged=denied retirement=pass restart=pass background=pass\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
