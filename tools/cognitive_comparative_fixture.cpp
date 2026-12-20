#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
using namespace graphene;
using Clock=std::chrono::steady_clock;
namespace fs=std::filesystem;
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
static void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
static long long ns(Clock::time_point start){return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();}
using Definitions=std::map<std::string,std::vector<std::string>>;
using Plans=std::vector<std::pair<size_t,size_t>>;
struct Plan {Plans code;size_t output=0;};
static Plan compile(const Definitions& d){
  Plan p;std::map<std::string,size_t> memo{{"x",0},{"y",1}};
  std::function<size_t(const std::string&)> visit=[&](const std::string& k){
    if(auto i=memo.find(k);i!=memo.end())return i->second;
    const auto& f=d.at(k);auto r=visit(f.at(0));
    for(size_t i=1;i<f.size();++i){auto right=visit(f[i]);p.code.emplace_back(r,right);r=p.code.size()+1;}
    return memo.emplace(k,r).first->second;
  };
  p.output=visit("r");return p;
}
static int64_t execute(const Plan& p,int64_t x,int64_t y){
  std::vector<int64_t> v{x,y};v.reserve(2+p.code.size());
  for(auto [a,b]:p.code)v.push_back(v[a]*v[b]);
  return v.at(p.output);
}
static int64_t symbolic(const Definitions& d,int64_t x,int64_t y){
  std::map<std::string,int64_t> memo{{"x",x},{"y",y}};
  std::function<int64_t(const std::string&)> visit=[&](const std::string& k){
    if(auto i=memo.find(k);i!=memo.end())return i->second;
    const auto& f=d.at(k);auto r=visit(f.at(0));
    for(size_t i=1;i<f.size();++i)r*=visit(f[i]);
    return memo.emplace(k,r).first->second;
  };return visit("r");
}
struct Metric{size_t correct=0,answered=0,hits=0;long long elapsed=0;};
int main(){
 auto dir=fs::temp_directory_path()/("moolbase-l13-"+std::to_string(Clock::now().time_since_epoch().count()));
 GrapheneDB db;
 try{
  const std::map<std::string,int> exponent{{"alpha",2},{"beta",2},{"single",3}};
  std::map<std::string,Definitions> defs;
  std::map<std::string,uint32_t> seed_ids;
  auto start=Clock::now();
  for(const auto& [scope,n]:exponent)defs[scope]={{"p",std::vector<std::string>(n,"x")},{"r",{"p","y"}}};
  const auto reference_setup=ns(start);
  start=Clock::now();std::map<std::string,Plan> plans;
  for(const auto& [scope,d]:defs)plans.emplace(scope,compile(d));
  const auto compile_ns=ns(start);
  start=Clock::now();DBOptions o;o.dimension=3;check(db.open(dir,o));ModelWorldScheduler host;FiberBundleBuilder fibers;
  for(const auto& [scope,d]:defs)for(const auto& [out,factors]:d){
    uint32_t id=0;check(host.add_cognitive_seed(db,{scope,out,factors},"fixture",&id));
    if(out=="p")seed_ids[scope]=id;
  }
  auto ingest_ns=ns(start);
  start=Clock::now();CognitiveReport report;check(host.run_cognitive(db,{},&report));require(report.quiescent,"closure");
  auto learn_ns=ns(start);start=Clock::now();
  check(db.close());check(db.open(dir,o));auto restart_ns=ns(start);
  auto snap=db.snapshot();
  std::cout<<"setup\t"<<reference_setup<<"\t"<<compile_ns<<"\t"<<ingest_ns<<"\t"<<learn_ns<<"\t"<<restart_ns<<"\n";
  // Native host resolves and revalidates per request; no caller-selected IDs.
  auto native=[&](const std::string& scope,int64_t x,int64_t y)->std::optional<int64_t>{
    CognitiveSkillSelection selection;check(fibers.select_cognitive_skill(db,scope,"r",{"x","y"},128,&selection));
    if(selection.state==CognitiveSkillSelectionState::Unavailable)return std::nullopt;
    require(selection.state==CognitiveSkillSelectionState::Available&&selection.request,"ambiguous native");
    CognitiveSkillResult result;check(fibers.execute_cognitive_skill(db,*selection.request,{{{"x",x},{"y",y}}},&result));
    return result.values.at(0);
  };
  using Key=std::tuple<uint64_t,std::string,int64_t,int64_t>;
  std::map<Key,int64_t> cache;uint64_t revision=1;
  Metric direct,compiled,cached,mb,hybrid;
  auto score=[](Metric& m,std::optional<int64_t> v,int64_t expected,long long t){
    m.elapsed+=t;if(v){++m.answered;if(*v==expected)++m.correct;}
  };
  size_t rows=0;
  for(const auto& [scope,n]:exponent)for(int i=0;i<400;++i){
    // 300 distinct input pairs, 100 exact repeats per scope.
    int64_t x=i%4==3?i:i+1,y=2+(i/4)%11;
    int64_t expected=y;for(int j=0;j<n;++j)expected*=x;
    start=Clock::now();auto a=symbolic(defs.at(scope),x,y);score(direct,a,expected,ns(start));
    start=Clock::now();auto b=execute(plans.at(scope),x,y);score(compiled,b,expected,ns(start));
    start=Clock::now();Key key{revision,scope,x,y};auto it=cache.find(key);
    int64_t c;if(it!=cache.end()){c=it->second;++cached.hits;}else{c=symbolic(defs.at(scope),x,y);cache.emplace(key,c);}
    score(cached,c,expected,ns(start));
    start=Clock::now();auto v=native(scope,x,y);score(mb,v,expected,ns(start));
    start=Clock::now();auto h=native(scope,x,y);if(!h)h=symbolic(defs.at(scope),x,y);score(hybrid,h,expected,ns(start));
    ++rows;
  }
  require(db.snapshot()==snap,"query mutation");
  require(rows==1200&&direct.correct==rows&&compiled.correct==rows&&cached.correct==rows&&cached.hits==300&&mb.correct==800&&mb.answered==800&&hybrid.correct==rows,"benchmark mismatch");
  auto print=[](const char* name,const Metric& m){std::cout<<"metric\t"<<name<<"\t"<<m.answered<<"\t"<<m.correct<<"\t"<<m.hits<<"\t"<<m.elapsed<<"\n";};
  print("symbolic",direct);print("compiled",compiled);print("answer_cache",cached);print("moolbase",mb);print("moolbase_symbolic",hybrid);
  // Smaller live-model subset; no numerical answers are stored in the DB.
  size_t id=0;
  for(const auto& [scope,n]:exponent)for(int i=0;i<4;++i){
    int64_t x=i==3?4:i+2,y=i==3?5:i+3;
    int64_t expected=y;for(int j=0;j<n;++j)expected*=x;
    start=Clock::now();auto v=native(scope,x,y);auto elapsed=ns(start);
    std::cout<<"task\t"<<id++<<"\t"<<scope<<"\t"<<x<<"\t"<<y<<"\t"<<expected<<"\t"<<(v?std::to_string(*v):"-")<<"\t"<<elapsed<<"\n";
  }
  // Dependency retirement: conventional baselines explicitly version their
  // cache/compiled plans too, rather than being intentionally stale.
  CognitiveSkillSelection before;check(fibers.select_cognitive_skill(db,"alpha","r",{"x","y"},128,&before));
  require(before.request.has_value(),"pre-retirement");
  check(db.delete_node(seed_ids.at("alpha")));defs.at("alpha").erase("p");++revision;plans.erase("alpha");cache.clear();
  require(!native("alpha",2,3),"retired skill selected");
  CognitiveSkillResult stale;require(!fibers.execute_cognitive_skill(db,*before.request,{{{"x",2},{"y",3}}},&stale),"retired skill executed");
  bool missing=false;try{(void)symbolic(defs.at("alpha"),2,3);}catch(const std::out_of_range&){missing=true;}
  require(missing&&!plans.count("alpha")&&cache.empty(),"baseline stale dependency");
  std::cout<<"retirement\tpass\n";
  check(db.close());fs::remove_all(dir);return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
