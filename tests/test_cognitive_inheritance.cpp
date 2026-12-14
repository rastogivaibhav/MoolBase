#include "graphene/db.hpp"
#include "graphene/model_world.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace graphene;
namespace fs=std::filesystem;
static void require(bool b,const char* s){if(!b)throw std::runtime_error(s);}
static void check(Status s){if(!s)throw std::runtime_error(s.message);}
int main(){
  auto dir=fs::temp_directory_path()/("moolbase-inheritance-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  try{
    DBOptions o;o.dimension=3;check(db.open(dir,o));ModelWorldScheduler teacher;
    auto seed=[&](std::string scope,std::string out,std::vector<std::string> f){
      uint32_t id=0;check(teacher.add_cognitive_seed(db,{scope,out,f},"test",&id));return id;
    };
    auto a=seed("teacher","p",{"x","x"});seed("teacher","result",{"p","y"});
    seed("second","p",{"x","x"});seed("second","result",{"p","y"});
    CognitiveReport learned;check(teacher.run_cognitive(db,{},&learned));
    require(learned.quiescent&&learned.abstractions_added==1,"teacher failed");
    check(db.close());check(db.open(dir,o));
    // Independent consumers share one trusted database. They know only the
    // scoped goal and named values, not rule IDs, templates or parent IDs.
    FiberBundleBuilder consumer_b,consumer_c;
    CognitiveGoal goal{"teacher","result",128};
    CognitiveGoalResult result;
    auto snap=db.snapshot();
    check(consumer_b.execute_cognitive_goal(db,goal,{{{"x",3},{"y",4}}},&result));
    require(result.disposition==CognitiveGoalDisposition::Solved&&result.skill.values==std::vector<int64_t>{36}&&result.snapshot==snap,"consumer B");
    check(consumer_c.execute_cognitive_goal(db,{"second","result",128},{{{"x",-5},{"y",2}}},&result));
    require(result.disposition==CognitiveGoalDisposition::Solved&&result.skill.values==std::vector<int64_t>{50}&&db.snapshot()==snap,"consumer C");
    check(consumer_c.execute_cognitive_goal(db,{"other","result",128},{{{"x",3},{"y",4}}},&result));
    require(result.disposition==CognitiveGoalDisposition::NoSkill&&result.skill.values.empty(),"cross-scope substitution");
    check(consumer_c.execute_cognitive_goal(db,goal,{{{"p",3},{"y",4}}},&result));
    require(result.disposition==CognitiveGoalDisposition::NoSkill,"intermediate inputs treated as free symbols");
    require(!consumer_c.execute_cognitive_goal(db,goal,{{{"x",1},{"y",2}},{{"x",3},{"z",4}}},&result)&&result.skill.values.empty(),"mixed batch");
    require(!consumer_c.execute_cognitive_goal(db,goal,{{{"x",INT64_MAX},{"y",2}}},&result)&&result.skill.values.empty(),"overflow routed as miss");
    seed("third","p",{"u","u"});seed("third","result",{"p","v"});
    check(teacher.run_cognitive(db,{},&learned));
    check(consumer_c.execute_cognitive_goal(db,{"third","result",128},{{{"u",7},{"v",-2}}},&result));
    require(result.disposition==CognitiveGoalDisposition::Solved&&result.skill.values==std::vector<int64_t>{-98},"new local proof did not inherit");
    auto old_pattern=result.skill.binding.abstraction_id;
    check(db.delete_node(a));
    check(consumer_b.execute_cognitive_goal(db,goal,{{{"x",3},{"y",4}}},&result));
    require(result.disposition==CognitiveGoalDisposition::NoSkill,"retired local proof executed");
    check(consumer_c.execute_cognitive_goal(db,{"third","result",128},{{{"u",7},{"v",-2}}},&result));
    require(result.disposition==CognitiveGoalDisposition::NoSkill,"retired template reused");
    check(teacher.run_cognitive(db,{},&learned));
    check(consumer_c.execute_cognitive_goal(db,{"third","result",128},{{{"u",7},{"v",-2}}},&result));
    require(result.disposition==CognitiveGoalDisposition::Solved&&result.skill.binding.abstraction_id!=old_pattern,"relearned skill not discovered");
    check(db.close());fs::remove_all(dir);
    std::cout<<"shared_consumers=2 identity_free=pass scope_isolation=pass local_proof=pass retirement=pass relearn=pass restart=pass invalid_not_miss=pass\n";return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';db.close();fs::remove_all(dir);return 1;}
}
