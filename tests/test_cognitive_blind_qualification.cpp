#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
using namespace graphene;
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
static void require(bool b,const char* msg){if(!b)throw std::runtime_error(msg);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
static long long micros(Clock::time_point start){return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();}
struct Axiom {std::string scope,out;std::vector<std::string> factors;};
using Definitions=std::map<std::pair<std::string,std::string>,std::vector<std::string>>;
// Independent recursive evaluator over the original generated axioms only.
// No MoolBase rules, abstractions, proof metadata, or compiled plans enter it.
static int64_t reference(const Definitions& defs,const std::string& scope,
    const std::string& output,const CognitiveInputs& inputs,uint64_t& ops){
  std::map<std::string,int64_t> memo(inputs.begin(),inputs.end());
  std::function<int64_t(const std::string&)> visit=[&](const std::string& sym){
    if(auto it=memo.find(sym);it!=memo.end())return it->second;
    const auto& fs=defs.at({scope,sym});
    auto value=visit(fs.at(0));
    for(size_t i=1;i<fs.size();++i){value*=visit(fs[i]);++ops;}
    return memo.emplace(sym,value).first->second;
  };
  return visit(output);
}
int main(int argc,char** argv){
  // Separate streams ensure the challenge values are not used to seed learning.
  const uint64_t seed=argc>1?std::stoull(argv[1]):20261214;
  std::mt19937_64 structures(seed),inputs(seed^0x9e3779b97f4a7c15ULL);
  uint64_t checked=0,reference_ops=0,native_ops=0,discoveries=0,abstractions=0,uncovered=0,denied=0;
  long long learning_us=0,reference_us=0,native_us=0;
  std::set<std::pair<int,int>> shapes;
  constexpr int trials=12,rows_per_trial=64;
  auto root=fs::temp_directory_path()/("moolbase-blind-"+std::to_string(Clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    for(int trial=0;trial<trials;++trial){
      DBOptions options;options.dimension=3;check(db.open(root/std::to_string(trial),options));
      ModelWorldScheduler scheduler;FiberBundleBuilder fibers;
      const int n=2+structures()%6,m=2+structures()%3;
      shapes.insert({std::min(n,m),std::max(n,m)});
      std::vector<Axiom> axioms;
      // Three scopes have different names and, for the last one, a different
      // derivation topology. Only primitive equations enter the database.
      std::string scope[3],x[3],y[3],output[3];
      for(int j=0;j<3;++j){
        const auto tag=std::to_string(structures());
        scope[j]="s"+tag;x[j]="x"+tag;y[j]="y"+tag;output[j]="r"+tag;
        auto p="p"+tag,q="q"+tag;
        axioms.push_back({scope[j],p,std::vector<std::string>(n,x[j])});
        if(j==2){
          auto f=std::vector<std::string>(m-1,y[j]);f.push_back(p);
          axioms.push_back({scope[j],q,f});axioms.push_back({scope[j],output[j],{q,y[j]}});
        }else{
          auto f=std::vector<std::string>(m,y[j]);f.push_back(p);
          axioms.push_back({scope[j],output[j],f});
        }
      }
      // A locally derivable but nonrecurring shape must not be mistaken
      // for the learned template solely on the basis of its output name.
      axioms.push_back({"decoy","p",{"a","b"}});
      axioms.push_back({"decoy","result",{"p","c","d"}});
      std::shuffle(axioms.begin(),axioms.end(),structures);
      Definitions defs;
      for(const auto& a:axioms){
        defs.emplace(std::make_pair(a.scope,a.out),a.factors);
        check(scheduler.add_cognitive_seed(db,{a.scope,a.out,a.factors},"generated"));
      }
      const auto initial=db.node_count();
      std::vector<CognitiveAbstraction> patterns;size_t invalid=0;
      check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&invalid));
      require(patterns.empty(),"preloaded abstraction");
      auto start=Clock::now();CognitiveReport report;check(scheduler.run_cognitive(db,{},&report));
      learning_us+=micros(start);require(report.quiescent,"learning failed to converge");
      discoveries+=report.added;abstractions+=report.abstractions_added;
      require(db.node_count()>initial&&db.edge_count()==0,"invalid learning writes");
      check(db.close());check(db.open(root/std::to_string(trial),options));
      check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&invalid));
      require(invalid==0,"invalid abstraction after reopen");
      std::vector<CognitiveRule> rules;check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&invalid));
      // Host discovers a usable local binding from active records and the
      // available input names, without using expected answers or exponent shape.
      auto select=[&](const std::string& s,const std::string& o,const std::set<std::string>& names)
          ->std::optional<CognitiveSkillRequest>{
        for(const auto& r:rules){
          if(r.primitive||r.spec.scope!=s||r.spec.output!=o)continue;
          for(const auto& pattern:patterns){
            CognitiveBinding binding;
            if(fibers.bind_cognitive_abstraction(db,db.snapshot(),128,pattern.id,r.id,&binding)&&
               std::set<std::string>(binding.symbols.begin(),binding.symbols.end())==names)
              return CognitiveSkillRequest{pattern.id,r.id,s,o,128};
          }
        }
        return std::nullopt;
      };
      auto skill=select(scope[2],output[2],{x[2],y[2]});
      require(skill.has_value(),"held-out topology not covered");
      require(!select("decoy","result",{"a","b","c","d"}),"unrelated shape covered");
      ++uncovered;
      uint32_t grant=0;check(scheduler.grant_cognitive_skill(db,"authorized",*skill,&grant));
      // Numeric queries are generated only after learning, reopening and binding.
      std::vector<CognitiveInputs> batch;std::vector<int64_t> expected;
      for(int i=0;i<rows_per_trial;++i){
        int64_t a=static_cast<int64_t>(inputs()%7)-3,b=static_cast<int64_t>(inputs()%7)-3;
        batch.push_back({{x[2],a},{y[2],b}});
      }
      start=Clock::now();
      for(const auto& row:batch)expected.push_back(reference(defs,scope[2],output[2],row,reference_ops));
      reference_us+=micros(start);
      CognitiveSharedResult result;start=Clock::now();
      check(fibers.execute_shared_skill(db,"authorized",grant,batch,&result));
      native_us+=micros(start);
      require(result.skill.values==expected,"held-out arithmetic mismatch");
      native_ops+=result.skill.multiplications;checked+=expected.size();
      require(!fibers.execute_shared_skill(db,"unauthorized",grant,batch,&result)&&result.skill.values.empty(),"denial leaked results");++denied;
      check(db.delete_node(grant));
      require(!fibers.execute_shared_skill(db,"authorized",grant,batch,&result),"revoked grant executed");++denied;
      check(db.close());
    }
    fs::remove_all(root);
    std::cout<<"seed="<<seed<<" trials="<<trials<<" distinct_shapes="<<shapes.size()
      <<" heldout="<<checked<<" discoveries="<<discoveries<<" abstractions="<<abstractions
      <<" unsupported_abstentions="<<uncovered<<" denied_controls="<<denied
      <<" reference_ops="<<reference_ops<<" native_ops="<<native_ops
      <<" learning_us="<<learning_us<<" reference_us="<<reference_us<<" native_us="<<native_us<<'\n';
    return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(root);return 1;}
}
