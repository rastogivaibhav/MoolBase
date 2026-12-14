#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace graphene;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
static int64_t ns(Clock::time_point start){return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();}
struct Task{int id;bool product;int64_t x,y;};
int main(int argc,char** argv){
  bool emit=argc==2&&std::string(argv[1])=="--jsonl";
  auto dir=fs::temp_directory_path()/("moolbase-displacement-"+std::to_string(Clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    DBOptions o;o.dimension=3;check(db.open(dir,o));ModelWorldScheduler scheduler;
    auto seed=[&](std::string scope,std::string out,std::vector<std::string> factors){
      check(scheduler.add_cognitive_seed(db,{scope,out,factors},"test"));
    };
    for(auto scope:{"teacher","learner"}){seed(scope,"p",{"x","x"});seed(scope,"result",{"p","y"});}
    // New inputs are never supplied during discovery. The task family and
    // its fixed sequence are declared before training, not selected by hits.
    std::vector<Task> tasks;
    for(int i=0;i<24;++i)tasks.push_back({i,i%4!=3,1+i%5,1+(i*3)%7});
    auto route=[&](const Task& t){
      CognitiveGoalResult r;auto start=Clock::now();
      check(FiberBundleBuilder().execute_cognitive_goal(db,
        {t.product?"learner":"addition","result",128},{{{"x",t.x},{"y",t.y}}},&r));
      return std::pair{r,ns(start)};
    };
    size_t cold_misses=0;int64_t cold_ns=0;
    for(const auto& t:tasks){auto [r,time]=route(t);cold_ns+=time;
      require(r.disposition==CognitiveGoalDisposition::NoSkill,"cold task unexpectedly solved");++cold_misses;}
    auto start=Clock::now();CognitiveReport report;check(scheduler.run_cognitive(db,{},&report));
    auto training_ns=ns(start);
    require(report.quiescent&&report.abstractions_added==1,"learning fixture");
    check(db.close());check(db.open(dir,o));
    size_t native=0,misses=0,native_correct=0,reference_correct=0;
    int64_t route_ns=0,reference_ns=0;
    for(const auto& t:tasks){
      auto begin=Clock::now();volatile int64_t x=t.x,y=t.y;
      const int64_t reference=t.product?x*x*y:x+y;
      reference_ns+=ns(begin);
      const int64_t expected=t.product?t.y*t.x*t.x:t.x+t.y;
      reference_correct+=reference==expected;
      auto [r,time]=route(t);route_ns+=time;
      bool hit=r.disposition==CognitiveGoalDisposition::Solved;
      if(hit){++native;require(t.product&&r.skill.values.size()==1,"incorrect native routing");native_correct+=r.skill.values[0]==expected;}
      else{++misses;require(!t.product,"unexpected miss");}
      if(emit)std::cout<<"{\"kind\":\"task\",\"id\":"<<t.id<<",\"operation\":\""<<(t.product?"square_product":"addition")<<"\",\"x\":"<<t.x<<",\"y\":"<<t.y<<",\"expected\":"<<expected<<",\"native\":"<<(hit?"true":"false")<<",\"native_value\":"<<(hit?std::to_string(r.skill.values[0]):"null")<<",\"route_ns\":"<<time<<"}\n";
    }
    require(cold_misses==24&&native==18&&misses==6&&native_correct==18&&reference_correct==24,"coverage/correctness mismatch");
    // Invalid requests are not fallback opportunities.
    CognitiveGoalResult invalid;
    require(!FiberBundleBuilder().execute_cognitive_goal(db,{"learner","result",128},{{{"x",INT64_MAX},{"y",2}}},&invalid),"overflow treated as fallback");
    if(emit)std::cout<<"{\"kind\":\"summary\",\"tasks\":24,\"cold_misses\":24,\"native\":18,\"misses\":6,\"native_correct\":18,\"reference_correct\":24,\"training_ns\":"<<training_ns<<",\"cold_route_ns\":"<<cold_ns<<",\"warm_route_ns\":"<<route_ns<<",\"reference_ns\":"<<reference_ns<<"}\n";
    else std::cout<<"tasks=24 cold_misses=24 warm_native=18 warm_misses=6 native_correct=18 reference_correct=24 fallback_opportunities_reduced=75% invalid_not_miss=pass\n";
    check(db.close());fs::remove_all(dir);return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
