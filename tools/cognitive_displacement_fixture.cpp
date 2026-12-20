#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace graphene;
using Clock=std::chrono::steady_clock;
namespace fs=std::filesystem;
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
static void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
static long long us(Clock::time_point start){return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();}
int main(){
 auto dir=fs::temp_directory_path()/("moolbase-displacement-"+std::to_string(Clock::now().time_since_epoch().count()));
 GrapheneDB db;
 try{
  auto setup=Clock::now();DBOptions o;o.dimension=3;check(db.open(dir,o));
  ModelWorldScheduler host;FiberBundleBuilder fibers;
  for(const auto* scope:{"training","application"}){
    check(host.add_cognitive_seed(db,{scope,"square",{"x","x"}},"fixture"));
    check(host.add_cognitive_seed(db,{scope,"result",{"square","y"}},"fixture"));
  }
  CognitiveReport report;check(host.run_cognitive(db,{},&report));require(report.quiescent,"not learned");
  std::vector<CognitiveAbstraction> patterns;std::vector<CognitiveRule> rules;size_t bad=0;
  check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&bad));
  check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&bad));
  require(patterns.size()==1,"pattern missing");
  auto r=std::find_if(rules.begin(),rules.end(),[](auto& v){return !v.primitive&&v.spec.scope=="application";});
  require(r!=rules.end(),"rule missing");
  CognitiveSkillRequest req{patterns[0].id,r->id,"application","result",128};
  uint32_t grants[2];check(host.grant_cognitive_skill(db,"agent-a",req,&grants[0]));
  check(host.grant_cognitive_skill(db,"agent-b",req,&grants[1]));
  check(db.close());check(db.open(dir,o));
  std::cout<<"setup_us\t"<<us(setup)<<'\n';
  // The trusted host already knows which task type is public and unsupported.
  // Unknown tasks are not inferred from an authorization or execution error.
  // No prompts or task values entered the learning phase.
  for(int i=0;i<12;++i){
    int64_t x=i+2,y=(i%3)+2;
    bool native=i%3!=2;
    std::string principal=i%2?"agent-b":"agent-a";
    auto expected=native?x*x*y:x+y;
    if(native){
      CognitiveSharedResult result;auto start=Clock::now();
      check(fibers.execute_shared_skill(db,principal,grants[i%2],{{{"x",x},{"y",y}}},&result));
      auto elapsed=us(start);
      require(result.skill.values.size()==1&&result.skill.values[0]==expected,"native mismatch");
      std::cout<<"task\t"<<i<<"\t"<<principal<<"\tnative\t"<<x<<"\t"<<y<<"\t"<<expected<<"\t"<<result.skill.values[0]<<"\t"<<elapsed<<"\n";
    }else{
      std::cout<<"task\t"<<i<<"\t"<<principal<<"\tfallback\t"<<x<<"\t"<<y<<"\t"<<expected<<"\t-\t0\n";
    }
  }
  CognitiveSharedResult denied;
  require(!fibers.execute_shared_skill(db,"agent-b",grants[0],{{{"x",2},{"y",3}}},&denied),"wrong principal allowed");
  std::cout<<"denied_control\tpass\n";
  check(db.close());fs::remove_all(dir);return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
