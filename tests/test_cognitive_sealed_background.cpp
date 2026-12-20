#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>
#include <vector>
using namespace graphene;
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
static void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
static uint64_t cpu_us(){return static_cast<uint64_t>(1000000.0*std::clock()/CLOCKS_PER_SEC);}
static uint64_t disk(const fs::path& p){
 uint64_t bytes=0;for(const auto& e:fs::recursive_directory_iterator(p))if(e.is_regular_file()){std::error_code ec;auto n=e.file_size(ec);if(!ec)bytes+=n;}return bytes;
}
int main(int argc,char** argv){
 // Default short acceptance, explicitly bounded longer observation on demand.
 const int quiet_seconds=argc>1?std::stoi(argv[1]):2;
 if(quiet_seconds<1||quiet_seconds>3600)return 2;
 auto root=fs::temp_directory_path()/("moolbase-sealed-"+std::to_string(Clock::now().time_since_epoch().count()));
 GrapheneDB db,control;
 try{
  DBOptions opt;opt.dimension=3;check(db.open(root/"learn",opt));check(control.open(root/"control",opt));
  ModelWorldScheduler host;FiberBundleBuilder fibers;
  struct Task{std::string scope;int n;};
  const std::vector<Task> tasks{{"a",2},{"b",2},{"c",3},{"d",3},{"e",4},{"f",4},{"single",5}};
  for(auto* target:{&db,&control})for(const auto& t:tasks){
    check(host.add_cognitive_seed(*target,{t.scope,"p",std::vector<std::string>(t.n,"x")},"sealed"));
    check(host.add_cognitive_seed(*target,{t.scope,"r",{"p","y"}},"sealed"));
  }
  // No mutations, teacher imports or explicit run_cognitive calls after here.
  auto primitive=[&](GrapheneDB& target,uint64_t snap){
    std::vector<CognitiveRule> active;size_t bad=0;
    check(fibers.cognitive_rules(target,snap,128,&active,&bad));require(!bad,"invalid rules");
    std::vector<std::string> keys;
    for(const auto& r:active)if(r.primitive){
      auto k=std::to_string(r.id)+"|"+r.spec.scope+"|"+r.spec.output+"|"+r.domain;
      for(const auto& f:r.spec.factors)k+="|"+f;
      keys.push_back(k);
    }
    return keys;
  };
  const auto original=primitive(db,db.snapshot());
  const auto original_control=primitive(control,control.snapshot());
  const auto control_snapshot=control.snapshot();
  const auto start=Clock::now();
  const auto initial_cpu=cpu_us(),initial_disk=disk(root/"learn");
  size_t correct=0,probes=0,retries=0,last_coverage=0;
  uint64_t prior_cycles=0,prior_added=0,prior_abstracted=0,prior_pair_checks=0,prior_steps=0;
  auto elapsed=[&](){return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count();};
  std::mt19937_64 rng(2026121401);
  // Snapshot-consistent probes; retry only explicit concurrency races or a
  // changed snapshot. A proof error with unchanged snapshot is a test failure.
  auto assess=[&](GrapheneDB& target,bool count)->std::optional<size_t>{
    const auto snap=target.snapshot();size_t coverage=0,verified=0;
    auto expected=(&target==&db)?original:original_control;
    require(primitive(target,snap)==expected&&target.edge_count()==0,"seal changed");
    for(const auto& t:tasks){
      CognitiveSkillSelection selected;
      auto s=fibers.select_cognitive_skill(target,t.scope,"r",{"x","y"},128,&selected);
      if(!s){if(s.code==ErrorCode::LockBusy||target.snapshot()!=snap)return std::nullopt;check(s);}
      if(selected.snapshot!=snap)return std::nullopt;
      if(selected.state==CognitiveSkillSelectionState::Unavailable)continue;
      require(selected.state==CognitiveSkillSelectionState::Available&&selected.request,"ambiguous selection");
      std::vector<CognitiveInputs> rows;std::vector<int64_t> expected_values;
      for(int i=0;i<16;++i){
        int64_t x=int64_t(rng()%15)-7,y=int64_t(rng()%17)-8,p=1;
        for(int j=0;j<t.n;++j)p*=x;
        rows.push_back({{"x",x},{"y",y}});expected_values.push_back(p*y);
      }
      CognitiveSkillResult out;s=fibers.execute_cognitive_skill(target,*selected.request,rows,&out);
      if(!s){if(s.code==ErrorCode::LockBusy||target.snapshot()!=snap)return std::nullopt;check(s);}
      if(out.snapshot!=snap)return std::nullopt;
      require(out.values==expected_values&&t.scope!="single","incorrect native execution");
      verified+=rows.size();++coverage;
    }
    if(target.snapshot()!=snap)return std::nullopt;
    if(count){correct+=verified;++probes;}
    return coverage;
  };
  auto observe=[&](const char* phase){
    const auto observed_snapshot=db.snapshot();
    const auto before=db.cognition_status();
    auto coverage=assess(db,true);
    if(!coverage||db.snapshot()!=observed_snapshot){++retries;return;}
    auto baseline=assess(control,false);require(baseline&&*baseline==0&&control.snapshot()==control_snapshot,"static control changed");
    const auto r=db.cognition_status();
    if(db.snapshot()!=observed_snapshot||r.cycles!=before.cycles||r.state==CognitiveBackgroundState::Learning){++retries;return;}
    require(*coverage>=last_coverage,"sealed coverage regressed");last_coverage=*coverage;
    std::cout<<"point\t"<<elapsed()<<"\t"<<phase<<"\t"<<observed_snapshot<<"\t"<<*coverage<<"\t"
      <<prior_cycles+r.cycles<<"\t"<<prior_added+r.total_added<<"\t"<<prior_abstracted+r.total_abstractions_added
      <<"\t"<<cpu_us()-initial_cpu<<"\t"<<disk(root/"learn")<<"\n";
  };
  observe("initial");require(last_coverage==0,"initial coverage");
  CognitiveBackgroundOptions bg;bg.idle_ms=100;bg.poll_ms=10;bg.slice.max_records=128;bg.slice.max_new_rules=1;
  check(db.start_cognition(bg));
  bool interrupted=false;
  auto deadline=Clock::now()+20s;
  while(Clock::now()<deadline){
    auto r=db.cognition_status();
    require(r.state!=CognitiveBackgroundState::Failed&&r.state!=CognitiveBackgroundState::BudgetLimited,"worker blocked");
    if(!interrupted&&r.total_added>=3){
      check(db.stop_cognition());r=db.cognition_status();
      require(r.total_added>=3&&r.total_added<7,"interruption not mid-learning");
      prior_cycles+=r.cycles;prior_added+=r.total_added;prior_abstracted+=r.total_abstractions_added;
      prior_pair_checks+=r.total_pair_checks;prior_steps+=r.total_self_play_steps;
      // stopped report retains previous counters, reset on next start.
      const auto stopped=db.snapshot();
      std::this_thread::sleep_for(250ms);
      require(db.snapshot()==stopped,"stopped worker wrote");
      check(db.close());check(db.open(root/"learn",opt));require(db.snapshot()==stopped,"restart lost state");
      check(db.start_cognition(bg));interrupted=true;observe("resumed");
    }else observe("learning");
    if(interrupted&&db.cognition_status().state==CognitiveBackgroundState::Quiescent)break;
    std::this_thread::sleep_for(40ms);
  }
  require(interrupted&&db.cognition_status().state==CognitiveBackgroundState::Quiescent,"did not settle");
  observe("fixed_point");require(last_coverage==6,"final coverage");
  const auto settled=db.cognition_status();const auto fixed_snap=db.snapshot();
  require(prior_added+settled.total_added==7&&prior_abstracted+settled.total_abstractions_added==3,"duplicate discoveries");
  const auto quiet_cpu=cpu_us();const auto quiet_start=Clock::now();
  // No probes during this phase; measure process CPU with only the parked
  // worker and sleeping host. No resource attribution to individual threads.
  std::this_thread::sleep_for(std::chrono::seconds(quiet_seconds));
  const auto quiet_cpu_delta=cpu_us()-quiet_cpu;
  const auto quiet_ms=std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-quiet_start).count();
  const auto after=db.cognition_status();
  require(after.state==CognitiveBackgroundState::Quiescent&&after.cycles==settled.cycles&&db.snapshot()==fixed_snap&&
      after.total_pair_checks==settled.total_pair_checks&&after.total_self_play_steps==settled.total_self_play_steps,"redundant cognitive work at fixed point");
  observe("quiet_end");
  const auto total_cycles=prior_cycles+after.cycles,total_pairs=prior_pair_checks+after.total_pair_checks,total_steps=prior_steps+after.total_self_play_steps;
  check(db.stop_cognition());check(db.close());check(db.open(root/"learn",opt));
  require(db.snapshot()==fixed_snap&&assess(db,false)==std::optional<size_t>(6),"final restart");
  // Restarting the worker may re-review once, but must add no knowledge.
  check(db.start_cognition(bg));auto restart_deadline=Clock::now()+3s;
  while(db.cognition_status().state!=CognitiveBackgroundState::Quiescent&&Clock::now()<restart_deadline)std::this_thread::sleep_for(10ms);
  auto restarted=db.cognition_status();
  require(restarted.state==CognitiveBackgroundState::Quiescent&&restarted.cycles==1&&restarted.total_added==0&&restarted.total_abstractions_added==0&&db.snapshot()==fixed_snap,"restart duplicated learning");
  check(db.stop_cognition());
  std::cout<<"summary\t"<<elapsed()<<"\t"<<quiet_ms<<"\t"<<quiet_cpu_delta<<"\t"<<total_cycles<<"\t"<<total_pairs<<"\t"<<total_steps
    <<"\t"<<correct<<"\t"<<probes<<"\t"<<retries<<"\t"<<initial_disk<<"\t"<<disk(root/"learn")<<"\t"<<restarted.cycles<<"\n";
  check(db.close());check(control.close());fs::remove_all(root);return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();control.close();fs::remove_all(root);return 1;}
}
