#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace graphene;
namespace fs=std::filesystem;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
int main(){
  auto dir=fs::temp_directory_path()/("moolbase-skills-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    DBOptions o;o.dimension=3;check(db.open(dir,o));
    ModelWorldScheduler scheduler;FiberBundleBuilder fibers;
    auto seed=[&](std::string scope,std::string out,std::vector<std::string> f){
      uint32_t id=0;check(scheduler.add_cognitive_seed(db,{scope,out,f},"test",&id));return id;
    };
    auto a=seed("first","p",std::vector<std::string>(16,"x"));seed("first","e",{"p","t"});
    seed("second","k",std::vector<std::string>(16,"v"));seed("second","w",{"k","m"});
    CognitiveOptions opt;opt.max_factors=32;
    CognitiveReport learned;check(scheduler.run_cognitive(db,opt,&learned));
    require(learned.quiescent&&learned.abstractions_added==1,"skill shape not acquired");
    std::vector<CognitiveAbstraction> patterns;size_t bad=0;
    check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&bad));
    require(patterns.size()==1&&patterns[0].exponents==std::vector<uint32_t>{1,16},"unexpected template");
    const auto pattern=patterns[0].id;
    check(db.close());check(db.open(dir,o));
    // Third scope and all numerical inputs arrive after the pattern was learned.
    seed("heldout","z",std::vector<std::string>(16,"b"));seed("heldout","result",{"a","z"});
    check(scheduler.run_cognitive(db,opt,&learned));
    std::vector<CognitiveRule> rules;
    check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&bad));
    auto it=std::find_if(rules.begin(),rules.end(),[](const auto& r){return !r.primitive&&r.spec.scope=="heldout";});
    require(it!=rules.end(),"held-out local derivation missing");
    CognitiveSkillRequest request{pattern,it->id,"heldout","result",128};
    std::vector<CognitiveInputs> rows;
    std::vector<int64_t> expected;
    uint64_t plain_ops=0,optimized_ops=0;
    for(int i=0;i<1000;++i){
      int64_t x=(i%2?-2:2), y=(i%97)+1;
      if(i%3==0)y=-y;
      rows.push_back({{"a",y},{"b",x}});
      int64_t direct=y;for(int j=0;j<16;++j){direct*=x;++plain_ops;}
      int64_t power=x;for(int j=0;j<4;++j){power*=power;++optimized_ops;}
      require(direct==power*y,"reference implementations disagree");++optimized_ops;
      expected.push_back(direct);
    }
    CognitiveSkillResult result;
    auto snap=db.snapshot();
    check(fibers.execute_cognitive_skill(db,request,rows,&result));
    require(result.values==expected&&result.snapshot==snap&&db.snapshot()==snap,"held-out execution mismatch or write");
    require(result.multiplications==5000&&plain_ops==16000&&optimized_ops==5000,"unexpected arithmetic counts");
    require(result.plan_multiplications==5&&result.binding.scope=="heldout","incorrect plan or binding");
    const auto lo=std::numeric_limits<int64_t>::min(), hi=std::numeric_limits<int64_t>::max();
    check(fibers.execute_cognitive_skill(db,request,{{{"a",lo},{"b",1}},{{"a",hi},{"b",-1}},{{"a",-32768},{"b",8}},{{"a",0},{"b",lo}},{{"a",1},{"b",0}}},&result));
    require(result.values==std::vector<int64_t>{lo,hi,lo,0,0},"signed boundary/zero handling");
    require(!fibers.execute_cognitive_skill(db,request,{{{"a",1},{"b",1}},{{"a",32768},{"b",8}}},&result)&&result.values.empty(),"overflow or partial success");
    require(!fibers.execute_cognitive_skill(db,request,{{{"a",1},{"b",lo}}},&result)&&result.values.empty(),"huge magnitude overflow");
    require(!fibers.execute_cognitive_skill(db,request,{{{"a",1}}},&result),"missing input accepted");
    require(!fibers.execute_cognitive_skill(db,request,{{{"a",1},{"b",1},{"c",1}}},&result),"extra input accepted");
    require(!fibers.execute_cognitive_skill(db,request,{},&result),"empty batch accepted");
    require(!fibers.execute_cognitive_skill(db,request,std::vector<CognitiveInputs>(4097),&result),"oversize batch accepted");
    auto wrong=request;wrong.scope="first";
    require(!fibers.execute_cognitive_skill(db,wrong,rows,&result),"scope mismatch accepted");
    wrong=request;wrong.output="different";
    require(!fibers.execute_cognitive_skill(db,wrong,rows,&result),"output mismatch accepted");
    wrong=request;wrong.rule_id=a;
    require(!fibers.execute_cognitive_skill(db,wrong,rows,&result),"primitive as learned skill accepted");
    check(db.delete_node(a));
    require(!fibers.execute_cognitive_skill(db,request,rows,&result)&&result.values.empty(),"retired template executed");
    check(db.close());check(db.open(dir,o));
    require(!fibers.execute_cognitive_skill(db,request,rows,&result),"retired skill recovered");
    check(scheduler.run_cognitive(db,opt,&learned));
    check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&bad));
    require(patterns.size()==1&&patterns[0].id!=pattern,"skill not relearned");
    request.abstraction_id=patterns[0].id;
    check(fibers.execute_cognitive_skill(db,request,rows,&result));
    require(result.values==expected,"relearned skill mismatch");
    check(db.close());fs::remove_all(dir);
    std::cout<<"heldout=1000/1000 naive_multiplications="<<plain_ops<<" native_multiplications=5000 optimized_reference="<<optimized_ops<<" signed_bounds=pass overflow=pass applicability=pass retirement=pass restart=pass relearn=pass\n";return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
