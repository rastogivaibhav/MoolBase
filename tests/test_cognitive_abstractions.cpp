#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace graphene;
namespace fs=std::filesystem;
using namespace std::chrono_literals;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
template<class F>static void until(F f){auto end=std::chrono::steady_clock::now()+10s;while(!f()){if(std::chrono::steady_clock::now()>=end)throw std::runtime_error("background deadline");std::this_thread::sleep_for(5ms);}}
int main(){
  auto dir=fs::temp_directory_path()/("moolbase-abstractions-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    DBOptions o;o.dimension=3;check(db.open(dir,o));
    ModelWorldScheduler scheduler;FiberBundleBuilder fibers;
    auto seed=[&](std::string scope,std::string out,std::vector<std::string> f){
      uint32_t id=0;check(scheduler.add_cognitive_seed(db,{scope,out,f},"test",&id));return id;
    };
    auto a=seed("electrical","p",{"x","x"});seed("electrical","e",{"p","t"});
    seed("mechanical","k",{"v","v"});seed("mechanical","w",{"k","m"});
    seed("decoy","a",{"j","k"});seed("decoy","b",{"a","l"});
    std::vector<CognitiveAbstraction> patterns;size_t invalid=0;
    check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&invalid));
    require(patterns.empty(),"template preloaded");
    CognitiveBackgroundOptions bg;bg.idle_ms=20;bg.poll_ms=5;
    check(db.start_cognition(bg));
    until([&]{auto r=db.cognition_status();return r.state==CognitiveBackgroundState::Quiescent&&r.total_abstractions_added==1;});
    check(db.stop_cognition());
    check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&invalid));
    require(patterns.size()==1&&patterns[0].exponents==std::vector<uint32_t>{1,2}&&invalid==0,"wrong shape or single-scope promotion");
    auto pattern=patterns[0];auto id=pattern.id;
    require(db.edge_count()==0,"abstraction invented empirical evidence");
    check(db.close());check(db.open(dir,o));
    check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&invalid));
    require(patterns.size()==1&&patterns[0].id==id,"template not durable");
    // Entirely new scope added after discovery; binding requires local proof.
    seed("heldout","z",{"b","b"});seed("heldout","result",{"z","a"});
    CognitiveReport report;check(scheduler.run_cognitive(db,{},&report));
    require(report.quiescent&&report.abstractions_added==0,"duplicate abstraction");
    std::vector<CognitiveRule> rules;
    check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&invalid));
    auto it=std::find_if(rules.begin(),rules.end(),[](auto& r){return !r.primitive&&r.spec.scope=="heldout";});
    require(it!=rules.end(),"heldout proof missing");
    CognitiveBinding binding;
    check(fibers.bind_cognitive_abstraction(db,db.snapshot(),128,id,it->id,&binding));
    require(binding.scope=="heldout"&&binding.output=="result"&&binding.symbols==std::vector<std::string>{"a","b"},"incorrect heldout slot binding");
    auto decoy=std::find_if(rules.begin(),rules.end(),[](auto& r){return !r.primitive&&r.spec.scope=="decoy";});
    require(decoy!=rules.end()&&!fibers.bind_cognitive_abstraction(db,db.snapshot(),128,id,decoy->id,&binding),"arity-only match");
    require(!fibers.bind_cognitive_abstraction(db,db.snapshot(),128,id,a,&binding),"unverified primitive used as learned proof");
    // Corrupt metadata is not a valid template.
    auto forged=db.get_node(id).value();
    NodeInput fake;fake.content=forged.content;fake.vector=forged.vector;fake.metadata=forged.metadata;
    fake.metadata["cognition.exponents"]="1 1 1";require(!db.put_node(fake),"reserved record accepted");
    check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&invalid));
    require(patterns.size()==1&&invalid==0,"forged abstraction accepted");
    // Retire an original witness dependency: old abstraction is inactive,
    // but surviving scopes can independently establish a new abstraction.
    check(db.delete_node(a));
    require(!fibers.bind_cognitive_abstraction(db,db.snapshot(),128,id,it->id,&binding),"retired witness still usable");
    check(scheduler.run_cognitive(db,{},&report));
    require(report.quiescent&&report.abstractions_added==1,"surviving witnesses did not relearn template");
    check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&invalid));
    require(patterns.size()==1&&patterns[0].id!=id&&invalid==1,"retired abstraction remained active");
    check(db.close());fs::remove_all(dir);
    std::cout<<"abstraction_discovery=pass heldout_binding=pass multiplicity=pass forged_rejection=pass retirement=pass relearning=pass restart=pass background=pass\n";return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
