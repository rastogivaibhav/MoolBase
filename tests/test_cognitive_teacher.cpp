#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace graphene;
namespace fs=std::filesystem;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
int main(int argc,char** argv){
 auto dir=fs::temp_directory_path()/("moolbase-teacher-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 GrapheneDB db;
 try{
  DBOptions o;o.dimension=3;check(db.open(dir,o));
  ModelWorldScheduler host;FiberBundleBuilder fibers;
  uint32_t dep=0;
  check(host.add_cognitive_seed(db,{"lab","p",{"x","x"}},"test",&dep));
  check(host.add_cognitive_seed(db,{"lab","q",{"p","y"}},"test"));
  check(host.add_cognitive_seed(db,{"lab","r",{"q","z"}},"test"));
  check(host.add_cognitive_seed(db,{"other","p",{"v","v"}},"test"));
  check(host.add_cognitive_seed(db,{"other","q",{"p","m"}},"test"));
  check(host.add_cognitive_seed(db,{"other","r",{"q","t"}},"test"));
  TeacherProcedureReport result;auto snap=db.snapshot();
  require(!host.import_teacher_procedure(db,{{"lab","r",{"x","y","z"}},"fixture"},100000,&result)&&result.verification.verdict==CognitiveVerdict::Refuted,"wrong proposal accepted");
  require(!host.import_teacher_procedure(db,{{"lab","r",{"v","v","y","z"}},"fixture"},100000,&result),"cross-scope proposal accepted");
  require(!host.import_teacher_procedure(db,{{"lab","r",{"x","x","y","z"}},"fixture"},1,&result)&&result.verification.verdict==CognitiveVerdict::Inconclusive,"budget ignored");
  require(db.snapshot()==snap&&db.edge_count()==0,"failed proposal mutated knowledge");
  std::vector<std::string> factors={"x","x","y","z"};
  if(argc>1){factors.clear();for(int i=1;i<argc;++i)factors.emplace_back(argv[i]);}
  check(host.import_teacher_procedure(db,{{"lab","r",factors},argc>1?"local-model":"fixture"},100000,&result));
  require(result.created&&result.rule_id.has_value(),"teacher shortcut not persisted");
  const auto teacher=*result.rule_id;
  require(db.node_count()==7,"teacher should publish one rule without closure");
  auto n=db.get_node(teacher);
  require(n&&n->metadata.at("cognition.kind")=="teacher"&&n->metadata.at("cognition.teacher_source")== (argc>1?"local-model":"fixture"),"teacher provenance missing");
  check(host.import_teacher_procedure(db,{{"lab","r",factors},"duplicate"},100000,&result));
  require(!result.created&&result.rule_id==teacher&&db.node_count()==7,"duplicate teacher shortcut");
  check(host.import_teacher_procedure(db,{{"other","r",{"v","v","m","t"}},"fixture"},100000,&result));
  check(db.close());check(db.open(dir,o));
  std::vector<CognitiveRule> rules;size_t bad=0;
  check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&bad));
  require(rules.size()==8&&bad==0,"teacher replay failed");
  auto learned=std::find_if(rules.begin(),rules.end(),[&](auto& r){return r.id==teacher;});
  require(learned!=rules.end()&&!learned->primitive&&learned->seed_ancestors.size()==3,"teacher not conditional on seed lineage");
  CognitiveReport cr;check(host.run_cognitive(db,{},&cr));require(cr.quiescent,"closure");
  std::vector<CognitiveAbstraction> patterns;
  check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&bad));
  auto a=std::find_if(patterns.begin(),patterns.end(),[](auto& p){return p.exponents==std::vector<uint32_t>{1,1,2};});
  require(a!=patterns.end(),"teacher-derived pattern absent");
  CognitiveSkillRequest req{a->id,teacher,"lab","r",128};
  uint32_t grant=0;check(host.grant_cognitive_skill(db,"student",req,&grant));
  std::vector<CognitiveInputs> rows;std::vector<int64_t> expected;
  for(int64_t i=-4;i<=5;++i)for(int64_t j=-5;j<=4;++j){
    rows.push_back({{"x",i},{"y",j},{"z",3}});expected.push_back(i*i*j*3);
  }
  CognitiveSharedResult actual;check(fibers.execute_shared_skill(db,"student",grant,rows,&actual));
  require(actual.skill.values==expected,"held-out teacher skill incorrect");
  // Ordinary writes cannot append a teacher record even with genuine seed IDs.
  const auto before_forgery=db.snapshot();
  NodeInput fake;fake.content=n->content;fake.vector=n->vector;fake.metadata=n->metadata;
  fake.metadata["cognition.factors"]="x y z";require(!db.put_node(fake),"forged teacher accepted");
  check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&bad));
  require(bad==0&&db.snapshot()==before_forgery&&
          std::none_of(rules.begin(),rules.end(),[](const auto& rule){
            return rule.teacher&&rule.spec.factors==std::vector<std::string>{"x","y","z"};
          }),"forged teacher shortcut replayed");
  check(db.delete_node(dep));
  require(!fibers.execute_shared_skill(db,"student",grant,rows,&actual),"retired teacher dependency executed");
  check(db.close());check(db.open(dir,o));
  check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&bad));
  require(std::none_of(rules.begin(),rules.end(),[&](auto& r){return r.id==teacher;}),"retired teacher recovered");
  check(db.close());fs::remove_all(dir);
  std::cout<<"teacher_shortcut=pass heldout=100/100 wrong_proposal=denied scope=pass budget=pass replay=pass forged=denied retirement=pass provenance=pass\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
