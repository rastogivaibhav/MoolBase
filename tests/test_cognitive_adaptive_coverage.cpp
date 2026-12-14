#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace graphene;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
static void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
struct Problem {std::string scope;int exponent;};
int main(){
 auto root=fs::temp_directory_path()/("moolbase-growth-"+std::to_string(Clock::now().time_since_epoch().count()));
 GrapheneDB learner,static_db;
 try{
  DBOptions o;o.dimension=3;check(learner.open(root/"learner",o));check(static_db.open(root/"static",o));
  ModelWorldScheduler host;FiberBundleBuilder fibers;
  const std::vector<Problem> tasks{{"a",2},{"b",2},{"c",3},{"d",3},{"e",4},{"f",4},{"singleton",5}};
  for(auto* db:{&learner,&static_db})for(const auto& task:tasks){
    check(host.add_cognitive_seed(*db,{task.scope,"p",std::vector<std::string>(task.exponent,"x")},"fixture"));
    check(host.add_cognitive_seed(*db,{task.scope,"r",{"p","y"}},"fixture"));
  }
  auto primitive=[&](GrapheneDB& db){
    std::vector<CognitiveRule> active;size_t invalid=0;check(fibers.cognitive_rules(db,db.snapshot(),128,&active,&invalid));
    std::vector<std::pair<uint32_t,CognitiveSpec>> out;
    for(const auto& r:active)if(r.primitive)out.emplace_back(r.id,r.spec);
    return out;
  };
  const auto original=primitive(learner);
  auto verify_sealed=[&](){
    auto current=primitive(learner);require(current.size()==original.size(),"primitive count changed");
    for(size_t i=0;i<current.size();++i){
      const auto& a=current[i];const auto& b=original[i];
      require(a.first==b.first&&a.second.scope==b.second.scope&&a.second.output==b.second.output&&a.second.factors==b.second.factors,"primitive content changed");
    }
    require(learner.edge_count()==0,"observations injected");
  };
  const auto static_snap=static_db.snapshot();
  uint64_t derived=0,abstracted=0,correct=0,baseline_rows=0;
  size_t last_coverage=0;std::vector<size_t> growth;
  auto assess=[&](GrapheneDB& db,int checkpoint,bool count){
    auto snap=db.snapshot();size_t coverage=0;
    for(const auto& task:tasks){
      // Host supplies exact task identity and inputs, never a rule/template ID.
      CognitiveSkillSelection select;
      check(fibers.select_cognitive_skill(db,task.scope,"r",{"x","y"},128,&select));
      require(select.snapshot==snap,"selection snapshot");
      if(select.state==CognitiveSkillSelectionState::Unavailable)continue;
      require(select.state==CognitiveSkillSelectionState::Available&&select.request.has_value(),"unexpected ambiguity");
      std::vector<CognitiveInputs> rows;std::vector<int64_t> expected;
      // Different probes per checkpoint. They never enter the database.
      for(int i=0;i<32;++i){
        const int64_t x=((i+checkpoint*3)%7)-3,y=((i*3+checkpoint)%11)-5;
        rows.push_back({{"x",x},{"y",y}});
        int64_t p=1;for(int n=0;n<task.exponent;++n)p*=x;
        expected.push_back(p*y); // independent evaluator of p=x^n; r=p*y
      }
      CognitiveSkillResult result;check(fibers.execute_cognitive_skill(db,*select.request,rows,&result));
      require(result.snapshot==snap&&result.values==expected,"wrong native answer");
      require(task.scope!="singleton","unwitnessed pattern promoted");
      ++coverage;if(count)correct+=rows.size();
    }
    require(db.snapshot()==snap,"probe wrote to database");
    return coverage;
  };
  CognitiveOptions opt;opt.max_epochs=1;opt.max_new_rules=1;opt.max_records=128;
  for(int checkpoint=0;checkpoint<=16;++checkpoint){
    verify_sealed();
    const auto coverage=assess(learner,checkpoint,true);
    require(assess(static_db,checkpoint,false)==0&&static_db.snapshot()==static_snap,"static control changed");
    // Conventional symbolic computation can solve all seven task families from t0.
    for(const auto& task:tasks)for(int i=0;i<32;++i){
      int64_t x=((i+checkpoint*3)%7)-3,y=((i*3+checkpoint)%11)-5,p=1;
      for(int n=0;n<task.exponent;++n)p*=x;
      require(p*y>=-1215&&p*y<=1215,"reference bound");++baseline_rows;
    }
    require(coverage>=last_coverage,"coverage regressed without changed axioms");
    if(growth.empty()||growth.back()!=coverage)growth.push_back(coverage);
    last_coverage=coverage;
    std::cout<<"checkpoint="<<checkpoint<<" primitives="<<original.size()<<" derived="<<derived<<" abstractions="<<abstracted<<" native_coverage="<<coverage<<"/7 static_coverage=0/7 symbolic_coverage=7/7\n";
    if(checkpoint==16)throw std::runtime_error("did not reach fixed point");
    CognitiveReport report;check(host.run_cognitive(learner,opt,&report));
    derived+=report.added;abstracted+=report.abstractions_added;
    if(report.quiescent){
      require(coverage==6,"final coverage");break;
    }
    require(report.added+report.abstractions_added==1,"slice did not progress");
  }
  require(growth==std::vector<size_t>{0,2,4,6}&&derived==7&&abstracted==3,"unexpected growth");
  check(learner.close());check(learner.open(root/"learner",o));verify_sealed();
  require(assess(learner,20,false)==6,"restart lost coverage");
  // No valid selection with mismatched input names or malformed requests.
  CognitiveSkillSelection selected;
  check(fibers.select_cognitive_skill(learner,"a","r",{"x","z"},128,&selected));
  require(selected.state==CognitiveSkillSelectionState::Unavailable&&!selected.request,"wrong input selected");
  require(!fibers.select_cognitive_skill(learner,"a","r",{"x","x"},128,&selected),"duplicate input accepted");
  check(fibers.select_cognitive_skill(learner,"a","r",{"x","y"},128,&selected));
  require(selected.state==CognitiveSkillSelectionState::Available,"pre-retirement selection");
  auto old=*selected.request;
  check(learner.delete_node(original.front().first));
  check(fibers.select_cognitive_skill(learner,"a","r",{"x","y"},128,&selected));
  require(selected.state==CognitiveSkillSelectionState::Unavailable,"retired dependency selected");
  CognitiveSkillResult result;
  require(!fibers.execute_cognitive_skill(learner,old,{{{"x",2},{"y",3}}},&result),"stale selection executed");
  check(learner.close());check(static_db.close());fs::remove_all(root);
  std::cout<<"growth=0,2,4,6 native_correct="<<correct<<" symbolic_rows="<<baseline_rows<<" sealed=pass static=pass restart=pass retirement=pass\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';learner.close();static_db.close();fs::remove_all(root);return 1;}
}
