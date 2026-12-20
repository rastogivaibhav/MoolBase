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
static void require(bool b,const char* m){if(!b)throw std::runtime_error(m);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}

// Exercise the public grant path as a fresh consumer. The host must never
// receive a stale or partial answer it could mistake for a successful route.
static void check_shared_routing(GrapheneDB& db, uint32_t grant) {
  FiberBundleBuilder consumer;
  const auto snapshot = db.snapshot();
  CognitiveSharedResult result;
  std::vector<CognitiveInputs> rows;
  std::vector<int64_t> expected;
  for (int64_t x = -4; x <= 4; ++x) {
    for (int64_t y : {-3, 0, 5}) {
      rows.push_back({{"x", x}, {"y", y}});
      expected.push_back(x * x * y);
    }
  }
  auto execute = [&] {
    check(consumer.execute_shared_skill(db, "agent-b", grant, rows, &result));
    require(result.principal == "agent-b" && result.grant_id == grant &&
            result.skill.snapshot == snapshot && result.skill.values == expected,
            "shared arithmetic or provenance mismatch");
  };
  auto reject = [&](const char* principal, const CognitiveInputs& last) {
    execute();  // Reuse a populated result to catch stale output on failure.
    const auto status = consumer.execute_shared_skill(
        db, principal, grant, {rows.front(), last}, &result);
    require(status.code == ErrorCode::InvalidInput, "invalid shared request succeeded");
    require(result.principal.empty() && result.grant_id == 0 && result.skill.values.empty(),
            "failed shared request exposed prior or partial output");
  };
  reject("agent-c", rows.back());
  reject("agent-b", {{"x", 3}});
  reject("agent-b", {{"x", 3}, {"z", 4}});
  reject("agent-b", {{"x", std::numeric_limits<int64_t>::max()}, {"y", 2}});
  execute();
  require(db.snapshot() == snapshot, "shared execution changed database state");
}

int main(){
 auto dir=fs::temp_directory_path()/("moolbase-shared-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
 GrapheneDB db;
 try{
  DBOptions o;o.dimension=3;check(db.open(dir,o));
  ModelWorldScheduler host;FiberBundleBuilder fibers;
  auto seed=[&](std::string scope,std::string out,std::vector<std::string> f){
    uint32_t id=0;check(host.add_cognitive_seed(db,{scope,out,f},"demo",&id));return id;};
  auto a=seed("a","p",{"x","x"});seed("a","result",{"p","y"});
  seed("b","p",{"x","x"});seed("b","result",{"p","y"});
  CognitiveReport cr;check(host.run_cognitive(db,{},&cr));
  std::vector<CognitiveAbstraction> patterns;std::vector<CognitiveRule> rules;size_t bad=0;
  check(fibers.cognitive_abstractions(db,db.snapshot(),128,&patterns,&bad));
  check(fibers.cognitive_rules(db,db.snapshot(),128,&rules,&bad));
  require(patterns.size()==1,"abstraction missing");
  auto local=std::find_if(rules.begin(),rules.end(),[](auto& r){return !r.primitive&&r.spec.scope=="b";});
  require(local!=rules.end(),"local rule missing");
  CognitiveSkillRequest skill{patterns[0].id,local->id,"b","result",128};
  uint32_t g1=0,g2=0;
  CognitiveSharedResult out;
  CognitiveInputs input{{"x",3},{"y",4}};
  require(!fibers.execute_shared_skill(db,"agent-b",0,{input},&out),"ungranted access");
  auto wrong=skill;wrong.scope="a";
  require(!host.grant_cognitive_skill(db,"agent-b",wrong,&g1),"wrong scope grant");
  check(host.grant_cognitive_skill(db,"agent-b",skill,&g1));
  auto original=db.get_node(g1).value();
  NodeInput forged;
  forged.vector=original.vector;
  forged.content=original.content;
  forged.metadata=original.metadata;
  forged.metadata["grant.principal"]="agent-c";
  require(!db.put_node(forged),"ordinary write copied a grant");
  check(host.grant_cognitive_skill(db,"agent-c",skill,&g2));
  require(g1!=g2,"grants not distinct");
  require(!fibers.execute_shared_skill(db,"agent-c",g1,{input},&out),"cross-principal access");
  check(fibers.execute_shared_skill(db,"agent-b",g1,{input},&out));
  require(out.skill.values==std::vector<int64_t>{36}&&out.grant_id==g1&&out.principal=="agent-b","agent-b execution");
  check(fibers.execute_shared_skill(db,"agent-c",g2,{{{"x",5},{"y",7}}},&out));
  require(out.skill.values==std::vector<int64_t>{175},"agent-c execution");
  check_shared_routing(db, g1);
  check(db.close());check(db.open(dir,o));
  check_shared_routing(db, g1);
  check(fibers.execute_shared_skill(db,"agent-b",g1,{input},&out));
  check(db.delete_node(g1));
  require(!fibers.execute_shared_skill(db,"agent-b",g1,{input},&out)&&out.skill.values.empty(),"revocation bypass");
  check(fibers.execute_shared_skill(db,"agent-c",g2,{input},&out));
  check(db.delete_node(a));
  require(!fibers.execute_shared_skill(db,"agent-c",g2,{input},&out),"retired witness bypass");
  check(db.close());check(db.open(dir,o));
  require(!fibers.execute_shared_skill(db,"agent-b",g1,{input},&out)&&!fibers.execute_shared_skill(db,"agent-c",g2,{input},&out),"restart revived permission");
  check(db.close());fs::remove_all(dir);
  std::cout<<"agents=2 shared_skill=pass default_deny=pass principal_binding=pass restart=pass revocation=pass retirement=pass\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
