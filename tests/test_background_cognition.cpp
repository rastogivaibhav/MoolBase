#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace graphene;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
template<class F> static void until(F f,const char* s){
  auto end=std::chrono::steady_clock::now()+10s;
  while(!f()){if(std::chrono::steady_clock::now()>=end)throw std::runtime_error(s);std::this_thread::sleep_for(5ms);}
}
int main(){
  auto dir=fs::temp_directory_path()/("moolbase-background-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    CognitiveBackgroundOptions bg;bg.idle_ms=40;bg.poll_ms=10;
    require(!db.start_cognition(bg),"started closed database");
    DBOptions opt;opt.dimension=3;check(db.open(dir,opt));
    ModelWorldScheduler scheduler;
    auto seed=[&](std::string out,std::vector<std::string> in){
      uint32_t id=0;
      until([&]{auto s=scheduler.add_cognitive_seed(db,{"lab",out,in},"test",&id);
        if(s)return true;if(s.code!=ErrorCode::LockBusy)check(s);return false;},"seed contention");
      return id;
    };
    auto a=seed("a",{"x","y"});seed("b",{"a","z"});seed("c",{"b","w"});seed("d",{"c","v"});
    require(db.node_count()==4,"default must not learn");
    std::this_thread::sleep_for(80ms);
    require(db.node_count()==4,"worker is not opt in");
    auto bad=bg;bad.poll_ms=0;require(!db.start_cognition(bad),"invalid poll interval accepted");
    check(db.start_cognition(bg));
    require(!db.start_cognition(bg),"duplicate worker accepted");
    // No reason/scheduler calls during autonomous learning.
    until([&]{auto r=db.cognition_status();return r.state==CognitiveBackgroundState::Quiescent&&r.total_added==6;},"native idle closure");
    auto r=db.cognition_status();auto snap=db.snapshot();
    std::this_thread::sleep_for(150ms);
    require(db.cognition_status().cycles==r.cycles&&db.snapshot()==snap,"busy looping at fixed point");
    // A foreground write must wake a parked worker, with no scheduler invocation.
    seed("e",{"d","q"});
    until([&]{auto x=db.cognition_status();return x.state==CognitiveBackgroundState::Quiescent&&x.total_added==10;},"no autonomous wake");
    // Ordinary reads and writes can overlap background work.
    std::atomic<bool> read_ok{true};
    std::jthread reader([&](std::stop_token stop){
      while(!stop.stop_requested()){
        if(!db.get_node(a).has_value()||db.dimension()!=3)read_ok=false;
        std::this_thread::sleep_for(1ms);
      }
    });
    for(int i=0;i<20;++i){NodeInput n;n.content="foreground";n.vector={1,0,0};check(db.put_node(n));std::this_thread::sleep_for(2ms);}
    reader.request_stop();reader.join();require(read_ok,"foreground reads failed");
    check(db.compact());
    check(db.backup(dir/"backup"));
    GrapheneDB restored;
    check(restored.open(dir/"backup",opt));
    check(restored.validate());
    require(restored.node_count()==db.node_count(),"backup lost cognitive records");
    check(restored.close());
    check(db.delete_node(a));
    until([&]{auto x=db.cognition_status();return x.state==CognitiveBackgroundState::Quiescent&&x.last_cycle.invalid_records>=4;},"retirement not revalidated");
    check(db.stop_cognition());check(db.stop_cognition());
    require(db.cognition_status().state==CognitiveBackgroundState::Stopped,"stop failed");
    require(db.cognition_status().total_added==10,"stop erased session counters");
    check(db.close());
    auto other=dir/"other";
    check(db.open(other,opt));
    auto clean=db.cognition_status();
    require(!clean.cycles&&!clean.total_added&&!clean.last_cycle.first_selected&&
            !clean.last_cycle.first_counterexample&&clean.last_status,"stale cognitive session");
    check(db.close());
    for(int mode=0;mode<3;++mode){
      auto restricted=opt;
      restricted.require_lattice=(mode==0);
      restricted.physical_lattice_storage=(mode!=0);
      restricted.physical_lattice_primary=(mode==2);
      check(db.open(dir/("restricted-"+std::to_string(mode)),restricted));
      CognitiveReport report;
      require(db.start_cognition(bg).code==ErrorCode::UnsupportedMode,"worker storage mode");
      require(scheduler.run_cognitive(db,{},&report).code==ErrorCode::UnsupportedMode,"scheduler storage mode");
      require(scheduler.add_cognitive_seed(db,{"lab","a",{"x","y"}},"test").code==ErrorCode::UnsupportedMode,
              "seed storage mode");
      require(!db.node_count(),"unsupported mode wrote data");
      check(db.close());
    }
    check(db.open(dir,opt));
    check(db.start_cognition(bg));check(db.close());
    require(db.cognition_status().state==CognitiveBackgroundState::Stopped,"close did not join");
    check(db.open(dir,opt));require(db.cognition_status().state==CognitiveBackgroundState::Stopped,"reopen started unexpected worker");
    std::vector<CognitiveRule> active;size_t invalid=0;
    check(FiberBundleBuilder().cognitive_rules(db,db.snapshot(),128,&active,&invalid));
    require(invalid>=4,"retired proof recovered");
    // A budget-limited worker must park instead of claiming a fixed point or spinning.
    auto tiny=bg;tiny.slice.max_pair_checks=1;check(db.start_cognition(tiny));
    until([&]{return db.cognition_status().state==CognitiveBackgroundState::BudgetLimited;},"budget not reported");
    auto cycles=db.cognition_status().cycles;std::this_thread::sleep_for(100ms);
    require(db.cognition_status().cycles==cycles,"budget limited busy loop");
    check(db.stop_cognition());
    BatchInput noise;
    NodeInput unrelated;
    unrelated.vector={1,0,0};
    unrelated.content="unrelated";
    unrelated.metadata["family"]="other";
    noise.nodes.assign(1024,unrelated);
    check(db.put_batch(noise));
    for(int i=0;i<64;++i){
      auto id=seed("retired",{"x","y"});
      check(db.delete_node(id));
    }
    require(db.cognitive_record_ids("cognition.schema","product-v1",db.snapshot(),2).size()==3,
            "lookup did not stop at overflow sentinel");
    check(db.start_cognition(tiny));
    until([&]{return db.cognition_status().cycles>0;},"worker stalled after churn");
    check(db.close());fs::remove_all(dir);
    std::cout<<"background_discoveries=10 idle_wake=pass quiescence=pass foreground=pass close=pass retirement=pass budget=pass\n";return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
