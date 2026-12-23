#include "graphene/cognitive.hpp"
#include "graphene/model_world.hpp"
#include "graphene/hypokosh.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <iterator>
#include <functional>
#include <limits>
#include <set>
#include <sstream>
#include <tuple>
#include <utility>

namespace graphene {
namespace {
constexpr char schema[] = "cognition.schema";
constexpr char version[] = "product-v1";
constexpr size_t hard_records = 4096;
constexpr size_t hard_factors = 32;

Status invalid(std::string message) {
  return Status::error(ErrorCode::InvalidInput, std::move(message));
}
bool token(const std::string& s) {
  if (s.empty() || s.size()>128) return false;
  return std::all_of(s.begin(),s.end(),[](unsigned char c) {
    return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||
           c=='.'||c==':'||c=='_'||c=='-';
  });
}
bool valid(const CognitiveSpec& s) {
  return token(s.scope)&&token(s.output)&&!s.factors.empty()&&
    s.factors.size()<=hard_factors&&
    std::is_sorted(s.factors.begin(),s.factors.end())&&
    std::all_of(s.factors.begin(),s.factors.end(),[&](const auto& x){
      return token(x)&&x!=s.output;
    });
}
using Key = std::tuple<std::string,std::string,std::vector<std::string>>;
Key key(const CognitiveSpec& s) {return {s.scope,s.output,s.factors};}
using OutputKey = std::pair<std::string,std::string>;
OutputKey output_key(const CognitiveSpec& s) {return {s.scope,s.output};}
std::string join(const std::vector<std::string>& v) {
  std::string s;
  for (const auto& x:v) {if (!s.empty()) s+=' ';s+=x;}
  return s;
}
bool parse_id(const std::string& s,uint32_t& id) {
  if(s.empty()||s.size()>10) return false;
  auto r=std::from_chars(s.data(),s.data()+s.size(),id);
  return r.ec==std::errc{}&&r.ptr==s.data()+s.size()&&std::to_string(id)==s;
}
std::vector<uint32_t> lineage(const CognitiveRule& a,const CognitiveRule& b) {
  std::vector<uint32_t> out;
  std::set_union(a.seed_ancestors.begin(),a.seed_ancestors.end(),
                 b.seed_ancestors.begin(),b.seed_ancestors.end(),std::back_inserter(out));
  return out;
}
bool parse(const Node& n,CognitiveRule& r) {
  const auto& m=n.metadata;
  auto get=[&](const char* k)->std::string {
    auto i=m.find(k);return i==m.end()?std::string{}:i->second;
  };
  if(get(schema)!=version) return false;
  const auto kind=get("cognition.kind");
  if(kind!="seed"&&kind!="derived"&&kind!="teacher")return false;
  r.id=n.id;r.primitive=kind=="seed";r.teacher=kind=="teacher";
  r.spec.scope=get("cognition.scope");r.spec.output=get("cognition.output");
  const auto encoded=get("cognition.factors");
  if(encoded.size()>hard_factors*129)return false;
  std::istringstream stream(encoded);std::string factor;
  while(stream>>factor)r.spec.factors.push_back(factor);
  if(join(r.spec.factors)!=encoded||!valid(r.spec))return false;
  r.domain=get("cognition.domain");
  if(!token(r.domain))return false;
  if(r.teacher){
    r.teacher_source=get("cognition.teacher_source");
    if(!token(r.teacher_source)||!get("cognition.consumer").empty()||!get("cognition.producer").empty())return false;
    const auto encoded_ids=get("cognition.teacher_seeds");
    if(encoded_ids.empty()||encoded_ids.size()>hard_records*11)return false;
    std::istringstream ids(encoded_ids);std::string part;std::vector<std::string> canonical;
    while(ids>>part){
      uint32_t id=0;if(!parse_id(part,id)||id>=r.id||(!r.seed_ancestors.empty()&&id<=r.seed_ancestors.back()))return false;
      r.seed_ancestors.push_back(id);canonical.push_back(part);
    }
    return r.seed_ancestors.size()>=2&&join(canonical)==encoded_ids;
  }
  if(!get("cognition.teacher_source").empty()||!get("cognition.teacher_seeds").empty())return false;
  if(r.primitive) {
    if(!get("cognition.consumer").empty()||!get("cognition.producer").empty())return false;
    r.seed_ancestors={r.id};return true;
  }
  return parse_id(get("cognition.consumer"),r.consumer)&&
    parse_id(get("cognition.producer"),r.producer)&&
    r.consumer<r.id&&r.producer<r.id&&r.consumer!=r.producer;
}
NodeInput rule_node(GrapheneDB& db,const CognitiveRule& r) {
  NodeInput n;
  n.content="Conditional product: "+r.spec.output+" = "+join(r.spec.factors);
  n.vector.assign(db.dimension(),0.0f);
  n.metadata={{schema,version},{"cognition.kind",r.primitive?"seed":r.teacher?"teacher":"derived"},
    {"cognition.scope",r.spec.scope},{"cognition.output",r.spec.output},
    {"cognition.factors",join(r.spec.factors)},{"cognition.domain",r.domain}};
  if(r.teacher){
    std::vector<std::string> ids;for(auto id:r.seed_ancestors)ids.push_back(std::to_string(id));
    n.metadata["cognition.teacher_source"]=r.teacher_source;
    n.metadata["cognition.teacher_seeds"]=join(ids);
  }else if(!r.primitive){
    n.metadata["cognition.consumer"]=std::to_string(r.consumer);
    n.metadata["cognition.producer"]=std::to_string(r.producer);
  }
  return n;
}
} // namespace

CognitiveChallenge DialecticEngine::challenge_composition(
    const CognitiveRule& consumer,const CognitiveRule& producer,
    const CognitiveSpec& candidate) const {
  if(!valid(consumer.spec)||!valid(producer.spec)||!valid(candidate))
    return {false,"invalid canonical expression"};
  if(consumer.id==producer.id||consumer.spec.scope!=producer.spec.scope||
     candidate.scope!=consumer.spec.scope||candidate.output!=consumer.spec.output)
    return {false,"scope, identity or output mismatch"};
  // Independent integer multiplicity check; no evaluation samples and no
  // floating-point confidence score can promote a failed substitution.
  std::map<std::string,int> counts;
  for(const auto& factor:consumer.spec.factors)++counts[factor];
  auto occurrence=counts.find(producer.spec.output);
  if(occurrence==counts.end()||occurrence->second==0)
    return {false,"no exact semantic bridge"};
  --occurrence->second;
  for(const auto& factor:producer.spec.factors)++counts[factor];
  for(const auto& factor:candidate.factors)--counts[factor];
  for(const auto& [symbol,count]:counts){
    (void)symbol;
    if(count!=0)return {false,"factor multiplicity mismatch"};
  }
  return {true,"exact substitution under seed axioms"};
}

CognitiveSelfPlayReport DialecticEngine::self_play(
    const std::vector<CognitiveRule>& active,const CognitiveSpec& candidate,
    size_t max_steps) const {
  CognitiveSelfPlayReport report;
  if(!valid(candidate)||max_steps==0||max_steps>1000000||active.size()>hard_records){
    report.budget_exhausted=max_steps==0;
    report.reason="invalid self-play input or budget";return report;
  }
  using Monomial=std::map<std::string,uint64_t>;
  // Bound expansion depth, number of distinct leaves and exponents separately
  // from the work budget. No huge integers or sampled arithmetic are needed.
  constexpr uint64_t max_exponent=1000000;
  constexpr size_t max_leaves=4096;
  constexpr size_t max_depth=64;
  auto step=[&](){
    if(report.steps>=max_steps){
      report.budget_exhausted=true;report.reason="self-play step budget";return false;
    }
    ++report.steps;return true;
  };
  std::map<std::string,std::vector<std::string>> definitions;
  std::set<std::string> ambiguous;
  for(const auto& rule:active){
    if(!step())return report;
    if(!rule.primitive||rule.spec.scope!=candidate.scope)continue;
    if(!valid(rule.spec)){report.reason="invalid scoped seed";return report;}
    auto [it,inserted]=definitions.emplace(rule.spec.output,rule.spec.factors);
    if(!inserted&&it->second!=rule.spec.factors)ambiguous.insert(rule.spec.output);
  }
  if(!definitions.count(candidate.output)){
    report.reason="output has no active seed definition";return report;
  }
  std::map<std::string,Monomial> memo;
  std::set<std::string> visiting;
  auto add=[&](Monomial& dst,const Monomial& src){
    for(const auto& [symbol,count]:src){
      if(!step())return false;
      auto& existing=dst[symbol];
      if(count>max_exponent-existing||dst.size()>max_leaves){
        report.reason="normalization complexity limit";return false;
      }
      existing+=count;
    }
    return true;
  };
  // This verifier deliberately does not reuse the candidate's proof parents
  // or the local substitution algorithm. Only scoped primitive axioms enter.
  std::function<const Monomial*(const std::string&,size_t)> expand;
  expand=[&](const std::string& symbol,size_t depth)->const Monomial*{
    if(!step())return nullptr;
    if(depth>max_depth){report.reason="normalization depth limit";return nullptr;}
    auto cached=memo.find(symbol);
    if(cached!=memo.end())return &cached->second;
    if(ambiguous.count(symbol)){report.reason="ambiguous reachable seed";return nullptr;}
    if(!visiting.insert(symbol).second){report.reason="cyclic reachable seed";return nullptr;}
    Monomial result;
    auto definition=definitions.find(symbol);
    if(definition==definitions.end())result.emplace(symbol,1);
    else for(const auto& factor:definition->second){
      auto term=expand(factor,depth+1);
      if(!term||!add(result,*term)){visiting.erase(symbol);return nullptr;}
    }
    visiting.erase(symbol);
    return &memo.emplace(symbol,std::move(result)).first->second;
  };
  auto normalize=[&](const std::vector<std::string>& factors,Monomial& result){
    for(const auto& factor:factors){
      auto term=expand(factor,0);
      if(!term||!add(result,*term))return false;
    }
    return true;
  };
  auto left=expand(candidate.output,0);
  if(!left)return report;
  auto compare=[&](const std::vector<std::string>& factors,bool generated,bool& same){
    Monomial right;
    if(!normalize(factors,right))return false;
    auto a=left->begin(),b=right.cbegin();
    same=true;
    while(a!=left->end()||b!=right.end()){
      if(!step())return false;
      std::string symbol;
      uint64_t x=0,y=0;
      if(b==right.end()||(a!=left->end()&&a->first<b->first)){
        symbol=a->first;x=a->second;++a;
      }else if(a==left->end()||b->first<a->first){
        symbol=b->first;y=b->second;++b;
      }else{
        symbol=a->first;x=a->second;y=b->second;++a;++b;
      }
      if(x!=y){
        same=false;
        if(!report.first_counterexample)
          report.first_counterexample=CognitiveCounterexample{
            std::move(symbol),x,y,factors,generated};
        return true;
      }
    }
    return true;
  };
  bool equal=false;
  if(!compare(candidate.factors,false,equal))return report;
  if(!equal){
    report.verdict=CognitiveVerdict::Refuted;
    report.reason="distinct exact normal forms";return report;
  }
  // Generate competing conjectures, rather than waiting for a caller to
  // supply one. Dropping or repeating a factor probes missing and duplicated
  // dependencies. Each counterexample is an exact assignment, not an
  // empirical observation or an additional independent evidence family.
  auto omitted=candidate.factors;
  omitted.erase(omitted.begin());
  auto repeated=candidate.factors;
  repeated.insert(repeated.begin(),candidate.factors.front());
  for(const auto* rival:{&omitted,&repeated}){
    bool same=false;
    if(!compare(*rival,true,same))return report;
    ++report.rivals_tested;
    if(!same)++report.rivals_refuted;
  }
  report.verdict=CognitiveVerdict::Equivalent;
  report.reason="equal exact normal forms; generated rivals evaluated";
  return report;
}

Status FiberBundleBuilder::cognitive_rules(const GrapheneDB& db,uint64_t snap,
    size_t max_records,std::vector<CognitiveRule>* out,size_t* invalid_records) const {
  if(!out||!invalid_records)return invalid("cognitive output required");
  out->clear();*invalid_records=0;
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  if(max_records==0||max_records>hard_records)return invalid("invalid record budget");
  const auto current=db.snapshot();
  if(snap==kInfVersion)snap=current;
  if(snap>current)return invalid("future cognitive snapshot");
  auto ids=db.cognitive_record_ids(schema,version,snap,max_records);
  if(ids.size()>max_records)return invalid("cognitive record budget exceeded");
  std::sort(ids.begin(),ids.end());
  std::vector<CognitiveRule> parsed;
  std::map<OutputKey,std::vector<std::string>> seed_definitions;
  std::set<OutputKey> ambiguous;
  for(auto id:ids){
    auto node=db.get_node(id,snap);CognitiveRule r;
    if(!node||!parse(*node,r)){++*invalid_records;continue;}
    if(r.primitive){
      const auto k=output_key(r.spec);
      auto [it,inserted]=seed_definitions.emplace(k,r.spec.factors);
      if(!inserted&&it->second!=r.spec.factors)ambiguous.insert(k);
    }
    parsed.push_back(std::move(r));
  }
  // Teacher shortcuts must be replayed against the complete scoped primitive
  // set at this snapshot, including seeds appearing after the shortcut.
  std::map<std::string,std::vector<CognitiveRule>> scoped_seeds;
  std::set<std::string> ambiguous_scopes;
  for(const auto& k:ambiguous)ambiguous_scopes.insert(k.first);
  for(const auto& r:parsed)if(r.primitive)scoped_seeds[r.spec.scope].push_back(r);
  size_t replay_remaining=1000000;
  std::map<uint32_t,CognitiveRule> active;
  const DialecticEngine dialectic(db);
  for(auto& r:parsed){
    if(r.primitive){
      if(ambiguous.count(output_key(r.spec))){++*invalid_records;continue;}
    }else if(r.teacher){
      auto found=scoped_seeds.find(r.spec.scope);
      if(found==scoped_seeds.end()||ambiguous_scopes.count(r.spec.scope)){
        ++*invalid_records;continue;
      }
      std::vector<uint32_t> ids;for(const auto& seed:found->second)ids.push_back(seed.id);
      if(ids!=r.seed_ancestors){++*invalid_records;continue;}
      if(!replay_remaining){out->clear();return invalid("teacher replay budget");}
      auto verify=dialectic.self_play(found->second,r.spec,replay_remaining);
      replay_remaining-=verify.steps;
      if(verify.budget_exhausted){out->clear();return invalid("teacher replay budget");}
      if(verify.verdict!=CognitiveVerdict::Equivalent){++*invalid_records;continue;}
    }else{
      auto a=active.find(r.consumer),b=active.find(r.producer);
      if(a==active.end()||b==active.end()||
         !dialectic.challenge_composition(a->second,b->second,r.spec).accepted){
        ++*invalid_records;continue;
      }
      r.seed_ancestors=lineage(a->second,b->second);
    }
    active.emplace(r.id,r);
    out->push_back(std::move(r));
  }
  return Status::ok();
}

namespace {
constexpr char abstraction_version[]="product-abstraction-v1";
using Shape=std::vector<uint32_t>;

std::vector<std::pair<uint32_t,std::string>> slots(const CognitiveSpec& spec){
  std::map<std::string,uint32_t> counts;
  for(const auto& factor:spec.factors)++counts[factor];
  std::vector<std::pair<uint32_t,std::string>> result;
  for(const auto& [symbol,n]:counts)result.emplace_back(n,symbol);
  std::sort(result.begin(),result.end());
  return result;
}
Shape shape(const CognitiveSpec& spec){
  Shape out;
  for(const auto& slot:slots(spec))out.push_back(slot.first);
  return out;
}
std::string encode_shape(const Shape& value){
  std::string out;
  for(auto n:value){if(!out.empty())out+=' ';out+=std::to_string(n);}
  return out;
}
NodeInput abstraction_node(GrapheneDB& db,const CognitiveAbstraction& a){
  NodeInput n;
  n.content="Conditional product pattern: "+encode_shape(a.exponents);
  n.vector.assign(db.dimension(),0.0f);
  n.metadata={{schema,abstraction_version},{"cognition.exponents",encode_shape(a.exponents)},
    {"cognition.first_witness",std::to_string(a.first_witness)},
    {"cognition.second_witness",std::to_string(a.second_witness)}};
  return n;
}
// Called with the same pinned rule view as the caller. Never accepts a
// template as a premise. Templates are computational metadata only.
Status read_abstractions(const GrapheneDB& db,uint64_t snap,size_t max_records,
    const std::vector<CognitiveRule>& active,std::vector<CognitiveAbstraction>* out,
    size_t* invalid_records){
  out->clear();*invalid_records=0;
  auto ids=db.cognitive_record_ids(schema,abstraction_version,snap,max_records);
  auto rule_count=db.cognitive_record_ids(schema,version,snap,max_records).size();
  if(rule_count>max_records||ids.size()>max_records-rule_count)
    return invalid("combined cognitive record budget exceeded");
  std::sort(ids.begin(),ids.end());
  std::map<uint32_t,const CognitiveRule*> by_id;
  for(const auto& r:active)by_id.emplace(r.id,&r);
  std::set<Shape> seen;
  for(auto id:ids){
    auto node=db.get_node(id,snap);
    if(!node){++*invalid_records;continue;}
    auto get=[&](const char* k){
      auto it=node->metadata.find(k);return it==node->metadata.end()?std::string{}:it->second;
    };
    CognitiveAbstraction a;a.id=id;
    if(!parse_id(get("cognition.first_witness"),a.first_witness)||
       !parse_id(get("cognition.second_witness"),a.second_witness)||
       a.first_witness>=a.second_witness||a.second_witness>=id){
      ++*invalid_records;continue;
    }
    auto x=by_id.find(a.first_witness),y=by_id.find(a.second_witness);
    if(x==by_id.end()||y==by_id.end()||x->second->primitive||y->second->primitive||
       x->second->spec.scope==y->second->spec.scope){
      ++*invalid_records;continue;
    }
    a.exponents=shape(x->second->spec);
    if(a.exponents!=shape(y->second->spec)||
       get("cognition.exponents")!=encode_shape(a.exponents)||
       !seen.insert(a.exponents).second){
      ++*invalid_records;continue;
    }
    out->push_back(std::move(a));
  }
  return Status::ok();
}
} // namespace

std::vector<CognitiveAbstraction> HypoKoshEngine::propose_abstractions(
    const std::vector<CognitiveRule>& active,
    const std::vector<CognitiveAbstraction>& existing,size_t limit) const {
  std::set<Shape> known;
  for(const auto& a:existing)known.insert(a.exponents);
  std::map<Shape,std::map<std::string,uint32_t>> groups;
  for(const auto& r:active){
    if(r.primitive||!valid(r.spec))continue;
    auto k=shape(r.spec);
    if(known.count(k))continue;
    auto& scopes=groups[k];
    auto [it,inserted]=scopes.emplace(r.spec.scope,r.id);
    if(!inserted)it->second=std::min(it->second,r.id);
  }
  std::vector<CognitiveAbstraction> result;
  for(const auto& [k,scopes]:groups){
    if(result.size()>=limit)break;
    if(scopes.size()<2)continue;
    // Two smallest witness IDs from different scopes, independent of
    // input ordering. This is structural recurrence, not evidence independence.
    std::vector<uint32_t> witnesses;
    for(const auto& entry:scopes)witnesses.push_back(entry.second);
    std::sort(witnesses.begin(),witnesses.end());
    result.push_back({0,k,witnesses[0],witnesses[1]});
  }
  return result;
}

Status FiberBundleBuilder::cognitive_abstractions(const GrapheneDB& db,uint64_t snap,
    size_t max_records,std::vector<CognitiveAbstraction>* out,size_t* invalid_records) const {
  if(!out||!invalid_records)return invalid("abstraction output required");
  out->clear();*invalid_records=0;
  if(snap==kInfVersion)snap=db.snapshot();
  std::vector<CognitiveRule> active;size_t bad=0;
  auto status=cognitive_rules(db,snap,max_records,&active,&bad);
  if(!status)return status;
  std::vector<CognitiveAbstraction> structural;
  status=read_abstractions(db,snap,max_records,active,&structural,invalid_records);
  if(!status)return status;
  std::map<uint32_t,const CognitiveRule*> by_id;
  for(const auto& r:active)by_id.emplace(r.id,&r);
  std::map<uint32_t,bool> verified;
  size_t remaining=1000000;
  DialecticEngine dwm(db);
  for(auto& a:structural){
    bool ok=true;
    for(auto id:{a.first_witness,a.second_witness}){
      auto it=verified.find(id);
      if(it==verified.end()){
        if(!remaining){out->clear();return invalid("abstraction verification budget");}
        auto trial=dwm.self_play(active,by_id.at(id)->spec,remaining);
        remaining-=trial.steps;
        if(trial.budget_exhausted){out->clear();return invalid("abstraction verification budget");}
        it=verified.emplace(id,trial.verdict==CognitiveVerdict::Equivalent).first;
      }
      ok=ok&&it->second;
    }
    if(ok)out->push_back(std::move(a));
    else ++*invalid_records;
  }
  return Status::ok();
}

Status FiberBundleBuilder::bind_cognitive_abstraction(const GrapheneDB& db,uint64_t snap,
    size_t max_records,uint32_t abstraction_id,uint32_t rule_id,CognitiveBinding* out) const {
  if(!out)return invalid("binding output required");
  *out={};
  if(snap==kInfVersion)snap=db.snapshot();
  std::vector<CognitiveAbstraction> patterns;size_t bad=0;
  auto status=cognitive_abstractions(db,snap,max_records,&patterns,&bad);
  if(!status)return status;
  auto a=std::find_if(patterns.begin(),patterns.end(),[&](const auto& x){return x.id==abstraction_id;});
  if(a==patterns.end())return invalid("inactive abstraction");
  std::vector<CognitiveRule> active;
  status=cognitive_rules(db,snap,max_records,&active,&bad);
  if(!status)return status;
  auto r=std::find_if(active.begin(),active.end(),[&](const auto& x){return x.id==rule_id;});
  if(r==active.end()||r->primitive||shape(r->spec)!=a->exponents)
    return invalid("no matching active derived rule");
  if(DialecticEngine(db).self_play(active,r->spec,1000000).verdict!=CognitiveVerdict::Equivalent)
    return invalid("local proof not independently verified");
  out->abstraction_id=a->id;out->rule_id=r->id;
  out->scope=r->spec.scope;out->output=r->spec.output;out->exponents=a->exponents;
  for(const auto& slot:slots(r->spec))out->symbols.push_back(slot.second);
  return Status::ok();
}

Status FiberBundleBuilder::select_cognitive_skill(const GrapheneDB& db,
    const std::string& scope,const std::string& output,
    const std::vector<std::string>& inputs,size_t max_records,
    CognitiveSkillSelection* out) const {
  if(!out)return invalid("skill selection output required");
  *out={};
  if(!token(scope)||!token(output)||inputs.empty()||inputs.size()>hard_factors||
      !max_records||max_records>hard_records)
    return invalid("invalid skill selection");
  std::set<std::string> names;
  for(const auto& input:inputs)
    if(!token(input)||input==output||!names.insert(input).second)
      return invalid("invalid or duplicate input name");
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  const auto snap=db.snapshot();
  CognitiveSkillSelection selection;selection.snapshot=snap;
  std::vector<CognitiveAbstraction> patterns;
  std::vector<CognitiveRule> active;
  size_t bad=0;
  auto status=cognitive_abstractions(db,snap,max_records,&patterns,&bad);
  if(!status)return status;
  status=cognitive_rules(db,snap,max_records,&active,&bad);
  if(!status)return status;
  std::map<Shape,uint32_t> by_shape;
  for(const auto& pattern:patterns)by_shape.emplace(pattern.exponents,pattern.id);
  std::optional<std::vector<std::string>> expression;
  size_t remaining=1000000;
  DialecticEngine dwm(db);
  for(const auto& r:active){
    if(r.primitive||r.spec.scope!=scope||r.spec.output!=output)continue;
    if(std::set<std::string>(r.spec.factors.begin(),r.spec.factors.end())!=names)continue;
    auto pattern=by_shape.find(shape(r.spec));
    if(pattern==by_shape.end())continue;
    if(!remaining)return invalid("skill selection verification budget");
    auto proof=dwm.self_play(active,r.spec,remaining);remaining-=proof.steps;
    // Invalid/inconclusive candidate is an explicit error, not permission
    // to fall back to an LLM or silently ignore an alternative.
    if(proof.verdict!=CognitiveVerdict::Equivalent)
      return invalid("skill selection proof not independently verified");
    if(expression&&*expression!=r.spec.factors){
      selection.state=CognitiveSkillSelectionState::Ambiguous;
      selection.request.reset();break;
    }
    expression=r.spec.factors;
    if(!selection.request||r.id<selection.request->rule_id)
      selection.request=CognitiveSkillRequest{pattern->second,r.id,scope,output,max_records};
    selection.state=CognitiveSkillSelectionState::Available;
  }
  if(!db.is_open()||db.snapshot()!=snap)
    return Status::error(ErrorCode::LockBusy,"skill selection snapshot changed; retry");
  *out=std::move(selection);return Status::ok();
}

static Status evaluate_product(const CognitiveBinding& binding,
    const std::vector<CognitiveInputs>& rows,CognitiveSkillResult& result);

Status FiberBundleBuilder::deduce_cognitive_product(const GrapheneDB& db,
    const std::string& scope,const std::string& output,const std::vector<CognitiveInputs>& rows,
    size_t max_records,CognitiveDeduction* out) const {
  if(!out)return invalid("deduction output required");
  *out={};
  if(!token(scope)||!token(output)||rows.empty()||rows.size()>4096||
      rows.front().empty()||rows.front().size()>hard_factors)
    return invalid("invalid deduction request");
  std::set<std::string> names;
  for(const auto& field:rows.front()){
    if(!token(field.first)||field.first==output)return invalid("invalid deduction input");
    names.insert(field.first);
  }
  for(const auto& row:rows){
    if(row.size()!=names.size())return invalid("deduction input arity mismatch");
    for(const auto& field:row)
      if(!names.count(field.first))return invalid("inconsistent deduction inputs");
  }
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  CognitiveDeduction answer;
  answer.snapshot=db.snapshot();
  std::vector<CognitiveRule> active;
  size_t bad=0;
  auto status=cognitive_rules(db,answer.snapshot,max_records,&active,&bad);
  if(!status)return status;
  // Replay also counts orphaned derivations after retirement. Those are
  // harmless, but a filtered conflicting primitive must never become a leaf.
  if(bad){
    std::set<uint32_t> seeds;
    for(const auto& r:active)if(r.primitive)seeds.insert(r.id);
    for(auto id:db.cognitive_record_ids(schema,version,answer.snapshot,max_records)){
      auto node=db.get_node(id,answer.snapshot);
      CognitiveRule r;
      if(!node||!parse(*node,r))return invalid("malformed cognitive record");
      if(r.primitive&&r.spec.scope==scope&&!seeds.count(id))
        return invalid("ambiguous scoped seed");
    }
  }
  // Only accept expansions to leaves. An intermediate supplied by the caller
  // could contradict its own definition even if the composed rule is valid.
  bool leaves=true;
  for(const auto& r:active)
    if(r.primitive&&r.spec.scope==scope&&names.count(r.spec.output))leaves=false;
  const CognitiveRule* match=nullptr;
  if(leaves)for(const auto& r:active){
    if(r.primitive||r.teacher||r.spec.scope!=scope||r.spec.output!=output)continue;
    if(std::set<std::string>(r.spec.factors.begin(),r.spec.factors.end())!=names)continue;
    if(match&&match->spec.factors!=r.spec.factors)return invalid("ambiguous deduction");
    if(!match||r.id<match->id)match=&r;
  }
  if(match){
    const auto trial=DialecticEngine(db).self_play(active,match->spec,1000000);
    if(trial.budget_exhausted||trial.verdict!=CognitiveVerdict::Equivalent||
       match->seed_ancestors.empty())return invalid("deduction proof failed");
    CognitiveBinding binding;
    for(const auto& [power,symbol]:slots(match->spec)){
      binding.symbols.push_back(symbol);
      binding.exponents.push_back(power);
    }
    CognitiveSkillResult batch;
    status=evaluate_product(binding,rows,batch);
    if(!status)return status;
    answer.derived_rule=match->id;
    answer.seed_ancestors=match->seed_ancestors;
    answer.values=std::move(batch.values);
  }
  if(!db.is_open()||db.snapshot()!=answer.snapshot)
    return Status::error(ErrorCode::LockBusy,"deduction snapshot changed; retry");
  *out=std::move(answer);
  return Status::ok();
}

Status FiberBundleBuilder::execute_cognitive_skill(const GrapheneDB& db,
    const CognitiveSkillRequest& request,const std::vector<CognitiveInputs>& rows,
    CognitiveSkillResult* out) const {
  if(!out)return invalid("skill result required");
  *out={};
  constexpr size_t max_rows=4096;
  if(rows.empty()||rows.size()>max_rows||!token(request.scope)||!token(request.output))
    return invalid("invalid skill request or batch size");
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  const auto snap=db.snapshot();
  CognitiveSkillResult result;
  result.snapshot=snap;
  auto status=bind_cognitive_abstraction(db,snap,request.max_records,
      request.abstraction_id,request.rule_id,&result.binding);
  if(!status)return status;
  const auto& binding=result.binding;
  if(binding.scope!=request.scope||binding.output!=request.output)
    return invalid("skill scope or output mismatch");
  status=evaluate_product(binding,rows,result);
  if(!status)return status;
  if(!db.is_open()||db.snapshot()!=snap)
    return Status::error(ErrorCode::LockBusy,"skill snapshot changed; retry");
  *out=std::move(result);
  return Status::ok();
}

static Status evaluate_product(const CognitiveBinding& binding,
    const std::vector<CognitiveInputs>& rows,CognitiveSkillResult& result){
  constexpr uint64_t magnitude_limit=uint64_t{1}<<63;
  const size_t n=binding.symbols.size();
  if(!n||n!=binding.exponents.size()||n>hard_factors)
    return invalid("invalid skill binding");
  size_t total_factors=0;
  for(auto exponent:binding.exponents){
    if(!exponent||exponent>hard_factors-total_factors)
      return invalid("invalid skill exponent");
    total_factors+=exponent;
  }

  // Compile a bounded, internal multiply-only register plan. The expression
  // and its exponents come from the verified binding, never caller bytecode.
  // Binary exponentiation exploits repeated factors; each power starts at
  // its input register and never emits a multiply by an artificial identity.
  struct Multiply {size_t left,right;};
  std::vector<Multiply> plan;
  auto emit=[&](size_t a,size_t b){
    plan.push_back({a,b});return n+plan.size()-1;
  };
  size_t answer=0;
  for(size_t slot=0;slot<n;++slot){
    const auto exponent=binding.exponents[slot];
    uint32_t bit=1;
    while(bit<=exponent/2)bit*=2;
    size_t power=slot;
    for(bit/=2;bit;bit/=2){
      power=emit(power,power);
      if(exponent&bit)power=emit(power,slot);
    }
    answer=slot==0?power:emit(answer,power);
  }
  if(plan.size()>hard_factors-1)return invalid("skill plan complexity");
  result.plan_multiplications=plan.size();
  result.values.reserve(rows.size());
  std::vector<uint64_t> registers(n+plan.size());
  for(const auto& row:rows){
    if(row.size()!=n)return invalid("skill input arity mismatch");
    bool zero=false,negative=false;
    for(size_t i=0;i<n;++i){
      auto input=row.find(binding.symbols[i]);
      if(input==row.end())return invalid("missing exact skill input");
      const auto value=input->second;
      zero=zero||value==0;
      if(value<0&&(binding.exponents[i]&1))negative=!negative;
      // Unsigned conversion and subtraction are defined modulo 2^64,
      // including INT64_MIN; no signed negation of that value.
      registers[i]=value<0?uint64_t{0}-static_cast<uint64_t>(value):
                           static_cast<uint64_t>(value);
    }
    // All names were validated first. A zero factor makes the exact product
    // zero regardless of other magnitudes, without false overflow.
    if(zero){result.values.push_back(0);continue;}
    for(size_t i=0;i<plan.size();++i){
      const auto a=registers[plan[i].left],b=registers[plan[i].right];
      if(b&&a>magnitude_limit/b)return invalid("skill arithmetic overflow");
      registers[n+i]=a*b;
      ++result.multiplications;
    }
    const auto magnitude=registers[answer];
    if(!negative&&magnitude>=magnitude_limit)return invalid("skill arithmetic overflow");
    if(negative&&magnitude==magnitude_limit)
      result.values.push_back(std::numeric_limits<int64_t>::min());
    else{
      const auto value=static_cast<int64_t>(magnitude);
      result.values.push_back(negative?-value:value);
    }
  }
  return Status::ok();
}

namespace {
constexpr char grant_schema[]="cognition.grant";
constexpr char grant_version[]="shared-skill-v1";
constexpr size_t max_grants=4096;
}

Status ModelWorldScheduler::grant_cognitive_skill(GrapheneDB& db,
    const std::string& principal,const CognitiveSkillRequest& skill,uint32_t* grant_id) const {
  if(!grant_id||!token(principal)||!token(skill.scope)||!token(skill.output)||
      !skill.max_records||skill.max_records>hard_records)
    return invalid("invalid shared skill grant");
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  const auto snap=db.snapshot();
  CognitiveBinding binding;
  auto s=FiberBundleBuilder().bind_cognitive_abstraction(db,snap,skill.max_records,
      skill.abstraction_id,skill.rule_id,&binding);
  if(!s)return s;
  if(binding.scope!=skill.scope||binding.output!=skill.output)
    return invalid("grant scope or output mismatch");
  if(db.cognitive_record_ids(grant_schema,grant_version,snap).size()>=max_grants)
    return invalid("grant record budget");
  NodeInput n;
  n.content="Host-authorized shared skill grant";
  n.vector.assign(db.dimension(),0.0f);
  n.metadata={{grant_schema,grant_version},{"grant.principal",principal},
      {"grant.abstraction",std::to_string(skill.abstraction_id)},
      {"grant.rule",std::to_string(skill.rule_id)},{"grant.scope",skill.scope},
      {"grant.output",skill.output},{"grant.max_records",std::to_string(skill.max_records)}};
  return db.put_node_at_snapshot(n,snap,grant_id);
}

Status FiberBundleBuilder::execute_shared_skill(const GrapheneDB& db,
    const std::string& principal,uint32_t grant_id,const std::vector<CognitiveInputs>& rows,
    CognitiveSharedResult* out) const {
  if(!out)return invalid("shared result required");
  *out={};
  if(!token(principal))return invalid("shared skill denied");
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  const auto snap=db.snapshot();
  auto node=db.get_node(grant_id,snap);
  if(!node)return invalid("shared skill denied");
  auto get=[&](const char* k){
    auto it=node->metadata.find(k);return it==node->metadata.end()?std::string{}:it->second;
  };
  CognitiveSkillRequest req;
  uint32_t records=0;
  if(get(grant_schema)!=grant_version||get("grant.principal")!=principal||
      !parse_id(get("grant.abstraction"),req.abstraction_id)||
      !parse_id(get("grant.rule"),req.rule_id)||
      !parse_id(get("grant.max_records"),records)||!records||records>hard_records||
      req.abstraction_id>=grant_id||req.rule_id>=grant_id)
    return invalid("shared skill denied");
  req.scope=get("grant.scope");req.output=get("grant.output");req.max_records=records;
  CognitiveSharedResult result;
  auto status=execute_cognitive_skill(db,req,rows,&result.skill);
  if(!status)return status;
  // Both authorization and proof execution must describe the same snapshot.
  // Neither the result nor the grant is a lease on future state.
  if(result.skill.snapshot!=snap||!db.is_open()||db.snapshot()!=snap)
    return Status::error(ErrorCode::LockBusy,"shared skill snapshot changed");
  result.principal=principal;result.grant_id=grant_id;
  *out=std::move(result);return Status::ok();
}

namespace {
constexpr char analogy_version[]="product-analogy-v1";
constexpr size_t analogy_max_symbols=8;
constexpr size_t analogy_max_scopes=32;
using ScopePair=std::pair<std::string,std::string>;

struct ScopeGraph {
  std::vector<CognitiveSpec> equations;
  std::vector<uint32_t> ids;
  std::set<std::string> symbols;
  bool supported{true};
};

// Only primitive records, including conflicting ones excluded by the
// operational view, are eligible. Never build a graph from learned shortcuts.
Status analogy_seeds(const GrapheneDB& db,uint64_t snap,size_t max_records,
    std::vector<CognitiveRule>* seeds){
  seeds->clear();
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  if(!max_records||max_records>hard_records||snap>db.snapshot())
    return invalid("invalid analogy snapshot or record budget");
  auto ids=db.cognitive_record_ids(schema,version,snap,max_records);
  auto patterns=db.cognitive_record_ids(schema,abstraction_version,snap);
  auto analogies=db.cognitive_record_ids(schema,analogy_version,snap);
  if(ids.size()+patterns.size()+analogies.size()>max_records)return invalid("analogy record budget");
  std::sort(ids.begin(),ids.end());
  for(auto id:ids){
    auto node=db.get_node(id,snap);
    CognitiveRule r;
    if(!node||!parse(*node,r))return invalid("malformed cognitive record");
    if(r.primitive)seeds->push_back(std::move(r));
  }
  return Status::ok();
}
std::string encode_mapping(const std::map<std::string,std::string>& mapping){
  std::vector<std::string> fields;
  for(const auto& [a,b]:mapping){fields.push_back(a);fields.push_back(b);}
  return join(fields);
}
std::string encode_ids(const std::vector<uint32_t>& ids){
  std::vector<std::string> fields;
  for(auto id:ids)fields.push_back(std::to_string(id));
  return join(fields);
}
NodeInput analogy_node(GrapheneDB& db,const CognitiveAnalogy& a){
  NodeInput n;n.content="Conditional relational analogy: "+a.source_scope+" / "+a.target_scope;
  n.vector.assign(db.dimension(),0.0f);
  n.metadata={{schema,analogy_version},{"cognition.source_scope",a.source_scope},
      {"cognition.target_scope",a.target_scope},{"cognition.mapping",encode_mapping(a.mapping)},
      {"cognition.analogy_seeds",encode_ids(a.seed_ids)}};
  return n;
}
Status read_analogies(const GrapheneDB& db,uint64_t snap,const CognitiveAnalogyBatch& batch,
    std::vector<CognitiveAnalogy>* out,size_t* invalid_records){
  out->clear();*invalid_records=0;
  if(batch.budget_exhausted)return invalid("analogy verification budget");
  std::map<ScopePair,const CognitiveAnalogy*> by_pair;
  for(const auto& a:batch.unique)by_pair.emplace(ScopePair{a.source_scope,a.target_scope},&a);
  auto ids=db.cognitive_record_ids(schema,analogy_version,snap);
  if(ids.size()>hard_records)return invalid("analogy record budget");
  std::sort(ids.begin(),ids.end());std::set<ScopePair> seen;
  for(auto id:ids){
    auto n=db.get_node(id,snap);
    if(!n){++*invalid_records;continue;}
    auto get=[&](const char* k){auto it=n->metadata.find(k);return it==n->metadata.end()?std::string{}:it->second;};
    ScopePair pair{get("cognition.source_scope"),get("cognition.target_scope")};
    auto it=by_pair.find(pair);
    if(it==by_pair.end()){++*invalid_records;continue;}
    auto a=*it->second;
    if(a.seed_ids.empty()||a.seed_ids.back()>=id||get("cognition.mapping")!=encode_mapping(a.mapping)||
       get("cognition.analogy_seeds")!=encode_ids(a.seed_ids)||!seen.insert(pair).second){
      ++*invalid_records;continue;
    }
    a.id=id;out->push_back(std::move(a));
  }
  return Status::ok();
}
} // namespace

CognitiveChallenge DialecticEngine::challenge_analogy(
    const std::vector<CognitiveSpec>& source,const std::vector<CognitiveSpec>& target,
    const std::map<std::string,std::string>& mapping) const {
  // Independent exact check of the entire directed, multiplicity-preserving
  // relation set, including absence of extra relations. No partial match.
  if(source.empty()||target.empty()||source.size()!=target.size()||
      source.size()>analogy_max_symbols||mapping.size()>analogy_max_symbols||
      source.front().scope==target.front().scope)return {false,"incompatible scopes"};
  using Relation=std::pair<std::string,std::vector<std::string>>;
  std::multiset<Relation> translated,expected;
  std::set<std::string> from,to,images;
  for(const auto& spec:source){
    if(!valid(spec)||spec.scope!=source.front().scope)return {false,"invalid source"};
    from.insert(spec.output);from.insert(spec.factors.begin(),spec.factors.end());
    auto out=mapping.find(spec.output);
    if(out==mapping.end())return {false,"missing output correspondence"};
    std::vector<std::string> factors;
    for(const auto& x:spec.factors){
      auto it=mapping.find(x);if(it==mapping.end())return {false,"missing factor correspondence"};
      factors.push_back(it->second);
    }
    std::sort(factors.begin(),factors.end());
    translated.emplace(out->second,std::move(factors));
  }
  for(const auto& spec:target){
    if(!valid(spec)||spec.scope!=target.front().scope)return {false,"invalid target"};
    to.insert(spec.output);to.insert(spec.factors.begin(),spec.factors.end());
    expected.emplace(spec.output,spec.factors);
  }
  if(mapping.size()!=from.size()||from.size()!=to.size())return {false,"not a total bijection"};
  for(const auto& [a,b]:mapping)
    if(!from.count(a)||!to.count(b)||!images.insert(b).second)return {false,"not a total bijection"};
  return translated==expected?CognitiveChallenge{true,"exact relation preservation"}:
                              CognitiveChallenge{false,"relation or multiplicity mismatch"};
}

CognitiveAnalogyBatch HypoKoshEngine::discover_analogies(
    const std::vector<CognitiveRule>& seeds,size_t max_checks) const {
  CognitiveAnalogyBatch result;
  if(!max_checks||max_checks>1000000||seeds.size()>hard_records){
    result.budget_exhausted=true;return result;
  }
  std::map<std::string,ScopeGraph> graphs;
  for(const auto& seed:seeds){
    if(!seed.primitive||!valid(seed.spec))continue;
    auto& g=graphs[seed.spec.scope];
    g.equations.push_back(seed.spec);g.ids.push_back(seed.id);
    g.symbols.insert(seed.spec.output);g.symbols.insert(seed.spec.factors.begin(),seed.spec.factors.end());
  }
  if(graphs.size()>analogy_max_scopes){result.budget_exhausted=true;return result;}
  for(auto& [scope,g]:graphs){
    (void)scope;
    std::set<std::string> outputs;
    for(const auto& equation:g.equations)
      if(!outputs.insert(equation.output).second)g.supported=false;
    if(g.symbols.size()>analogy_max_symbols||g.equations.size()>analogy_max_symbols)
      g.supported=false;
    // Cyclic relations are not an eligible analogy graph for this gate.
    std::map<std::string,std::vector<std::string>> defs;
    for(const auto& e:g.equations)defs.emplace(e.output,e.factors);
    if(g.supported){
      std::set<std::string> visiting,done;
      std::function<bool(const std::string&)> acyclic=[&](const std::string& x){
        if(done.count(x)||!defs.count(x))return true;
        if(!visiting.insert(x).second)return false;
        for(const auto& y:defs.at(x))if(!acyclic(y))return false;
        visiting.erase(x);done.insert(x);return true;
      };
      for(const auto& x:g.symbols)if(!acyclic(x)){g.supported=false;break;}
    }
    std::sort(g.ids.begin(),g.ids.end());
  }
  DialecticEngine dwm(db_);
  for(auto a=graphs.begin();a!=graphs.end();++a)for(auto b=std::next(a);b!=graphs.end();++b){
    const auto& x=a->second;const auto& y=b->second;
    if(!x.supported||!y.supported){++result.unsupported;continue;}
    if(x.symbols.size()!=y.symbols.size()||x.equations.size()!=y.equations.size()){
      ++result.refuted;continue;
    }
    std::vector<std::string> left(x.symbols.begin(),x.symbols.end()),right(y.symbols.begin(),y.symbols.end());
    std::map<std::string,std::string> winner;
    size_t matches=0;
    // Exhaustive candidate generation proves uniqueness within the supported
    // finite grammar; finding two witnesses is sufficient to abstain.
    do{
      if(result.checks>=max_checks){result.budget_exhausted=true;return result;}
      ++result.checks;
      std::map<std::string,std::string> mapping;
      for(size_t i=0;i<left.size();++i)mapping.emplace(left[i],right[i]);
      if(dwm.challenge_analogy(x.equations,y.equations,mapping).accepted){
        ++matches;if(matches==1)winner=std::move(mapping);else break;
      }
    }while(std::next_permutation(right.begin(),right.end()));
    if(matches==0){++result.refuted;continue;}
    if(matches>1){++result.ambiguous;continue;}
    CognitiveAnalogy learned;
    learned.source_scope=a->first;learned.target_scope=b->first;learned.mapping=std::move(winner);
    std::set_union(x.ids.begin(),x.ids.end(),y.ids.begin(),y.ids.end(),std::back_inserter(learned.seed_ids));
    result.unique.push_back(std::move(learned));
  }
  return result;
}

Status FiberBundleBuilder::cognitive_analogies(const GrapheneDB& db,uint64_t snap,size_t max_records,
    size_t max_checks,std::vector<CognitiveAnalogy>* out,size_t* invalid_records) const {
  if(!out||!invalid_records)return invalid("analogy output required");
  out->clear();*invalid_records=0;
  if(snap==kInfVersion)snap=db.snapshot();
  std::vector<CognitiveRule> seeds;
  auto s=analogy_seeds(db,snap,max_records,&seeds);
  if(!s)return s;
  auto batch=HypoKoshEngine(db).discover_analogies(seeds,max_checks);
  return read_analogies(db,snap,batch,out,invalid_records);
}

CognitiveProposalBatch HypoKoshEngine::propose_compositions(
    const std::vector<CognitiveRule>& rules,size_t max_pair_checks,
    size_t max_candidates,size_t max_factors) const {
  CognitiveProposalBatch report;
  std::set<Key> known;
  std::map<OutputKey,std::vector<const CognitiveRule*>> producers;
  std::map<OutputKey,std::set<std::string>> seed_consumers;
  std::map<uint32_t,std::string> seed_domains;
  std::vector<const CognitiveRule*> ordered;
  for(const auto& r:rules){
    if(!valid(r.spec))continue;
    known.insert(key(r.spec));
    producers[output_key(r.spec)].push_back(&r);
    ordered.push_back(&r);
    if(r.primitive){
      seed_domains.emplace(r.id,r.domain);
      for(const auto& factor:r.spec.factors)
        seed_consumers[{r.spec.scope,factor}].insert(r.spec.output);
    }
  }
  // Stable order even when a caller supplies an unordered active view.
  auto rule_less=[](const CognitiveRule* a,const CognitiveRule* b){return a->id<b->id;};
  std::sort(ordered.begin(),ordered.end(),rule_less);
  for(auto& entry:producers)std::sort(entry.second.begin(),entry.second.end(),rule_less);

  // Prefer a bridge with many distinct primitive downstream outputs, then
  // cross-domain coverage and more seed ancestors, then lower factor cost.
  // These are deterministic structural utility proxies, not truth scores.
  auto better=[](const CognitiveCandidate& a,const CognitiveCandidate& b){
    const auto& x=a.priority;const auto& y=b.priority;
    if(x.downstream_outputs!=y.downstream_outputs)return x.downstream_outputs>y.downstream_outputs;
    if(x.seed_domains!=y.seed_domains)return x.seed_domains>y.seed_domains;
    if(x.seed_ancestors!=y.seed_ancestors)return x.seed_ancestors>y.seed_ancestors;
    if(x.factor_cost!=y.factor_cost)return x.factor_cost<y.factor_cost;
    if(key(a.spec)!=key(b.spec))return key(a.spec)<key(b.spec);
    return std::tie(a.consumer,a.producer)<std::tie(b.consumer,b.producer);
  };
  using Ranked=std::set<CognitiveCandidate,decltype(better)>;
  Ranked ranked(better);
  std::map<Key,Ranked::iterator> retained;
  auto keep=[&](CognitiveCandidate candidate){
    auto k=key(candidate.spec);
    auto old=retained.find(k);
    if(old!=retained.end()){
      if(!better(candidate,*old->second))return;
      ranked.erase(old->second);retained.erase(old);
    }else if(ranked.size()>=max_candidates){
      report.proposal_budget_exhausted=true;
      if(ranked.empty()||!better(candidate,*std::prev(ranked.end())))return;
      auto last=std::prev(ranked.end());
      retained.erase(key(last->spec));ranked.erase(last);
    }
    auto pos=ranked.insert(std::move(candidate)).first;
    retained.emplace(std::move(k),pos);
  };

  // Index probes replace the Cartesian scan. Repeated occurrences of the
  // same factor need only one substitution per producer in this commutative
  // grammar. Count actual producer/consumer checks, not index lookups.
  for(const auto* a:ordered){
    std::string previous;
    for(const auto& factor:a->spec.factors){
      if(factor==previous)continue;
      previous=factor;
      auto matches=producers.find({a->spec.scope,factor});
      if(matches==producers.end())continue;
      for(const auto* b:matches->second){
        if(a->id==b->id)continue;
        if(report.pair_checks>=max_pair_checks){
          report.pair_budget_exhausted=true;
          report.candidates.assign(ranked.begin(),ranked.end());
          return report;
        }
        ++report.pair_checks;
        if(a->spec.factors.size()-1+b->spec.factors.size()>max_factors)continue;
        CognitiveSpec next=a->spec;
        next.factors.erase(std::find(next.factors.begin(),next.factors.end(),factor));
        next.factors.insert(next.factors.end(),b->spec.factors.begin(),b->spec.factors.end());
        std::sort(next.factors.begin(),next.factors.end());
        if(!valid(next)||known.count(key(next)))continue;
        ++report.eligible_proofs;
        CognitivePriority priority;
        auto consumers=seed_consumers.find(output_key(next));
        if(consumers!=seed_consumers.end())priority.downstream_outputs=consumers->second.size();
        auto ancestry=lineage(*a,*b);
        priority.seed_ancestors=ancestry.size();
        std::set<std::string> domains;
        for(auto id:ancestry){
          auto domain=seed_domains.find(id);
          if(domain!=seed_domains.end())domains.insert(domain->second);
        }
        priority.seed_domains=domains.size();
        priority.factor_cost=next.factors.size();
        keep({std::move(next),a->id,b->id,priority});
      }
    }
  }
  report.candidates.assign(ranked.begin(),ranked.end());
  return report;
}

Status ModelWorldScheduler::add_cognitive_seed(GrapheneDB& db,CognitiveSpec spec,
    std::string domain,uint32_t* out_id) const {
  std::sort(spec.factors.begin(),spec.factors.end());
  if(!valid(spec)||!token(domain))return invalid("invalid seed");
  std::vector<CognitiveRule> active;size_t bad=0;
  const auto snap=db.snapshot();
  auto s=FiberBundleBuilder().cognitive_rules(db,snap,hard_records,&active,&bad);
  if(!s)return s;
  // Conflicting or malformed historical records require an operator review,
  // except that inactive derived records may survive ordinary retirement.
  // Read all current seeds, including those excluded by replay.
  for(auto id:db.cognitive_record_ids(schema,version,snap)){
    auto node=db.get_node(id,snap);CognitiveRule r;
    if(!node||!parse(*node,r))return invalid("malformed cognitive record");
    if(!r.primitive||output_key(r.spec)!=output_key(spec))continue;
    if(r.spec.factors!=spec.factors)return invalid("conflicting primitive definition");
    if(out_id)*out_id=r.id;
    return Status::ok();
  }
  if(db.cognitive_record_ids(schema,version,snap).size()+
      db.cognitive_record_ids(schema,abstraction_version,snap).size()+
      db.cognitive_record_ids(schema,analogy_version,snap).size()>=hard_records)return invalid("record budget");
  CognitiveRule r;r.spec=std::move(spec);r.domain=std::move(domain);r.primitive=true;
  return db.put_node_at_snapshot(rule_node(db,r),snap,out_id);
}

Status ModelWorldScheduler::import_teacher_procedure(GrapheneDB& db,
    const TeacherProcedure& proposal,size_t max_steps,TeacherProcedureReport* report) const {
  if(!report)return invalid("teacher report required");
  *report={};
  auto spec=proposal.spec;
  if(spec.factors.size()>hard_factors)return invalid("teacher factor budget");
  std::sort(spec.factors.begin(),spec.factors.end());
  if(!valid(spec)||!token(proposal.source)||!max_steps||max_steps>1000000)
    return invalid("invalid teacher procedure");
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  const auto snap=db.snapshot();
  std::vector<CognitiveRule> active;size_t bad=0;
  auto status=FiberBundleBuilder().cognitive_rules(db,snap,hard_records,&active,&bad);
  if(!status)return status;
  // Use raw primitive records at the pinned snapshot, not just the active
  // projection (which excludes ambiguous definitions). An untrusted shortcut
  // cannot exploit an omitted conflicting axiom.
  std::vector<CognitiveRule> seeds;
  for(auto id:db.cognitive_record_ids(schema,version,snap)){
    auto n=db.get_node(id,snap);CognitiveRule r;
    if(!n||!parse(*n,r))return invalid("malformed cognitive record");
    if(r.primitive&&r.spec.scope==spec.scope)seeds.push_back(std::move(r));
  }
  std::sort(seeds.begin(),seeds.end(),[](const auto& a,const auto& b){return a.id<b.id;});
  std::map<std::string,std::vector<std::string>> definitions;
  for(const auto& seed:seeds){
    auto [it,inserted]=definitions.emplace(seed.spec.output,seed.spec.factors);
    if(!inserted&&it->second!=seed.spec.factors)return invalid("ambiguous teacher seed scope");
  }
  report->verification=DialecticEngine(db).self_play(seeds,spec,max_steps);
  if(report->verification.verdict!=CognitiveVerdict::Equivalent)
    return invalid("teacher proposal not independently verified");
  // Existing knowledge is not counted as a new teacher acquisition.
  for(const auto& r:active)if(key(r.spec)==key(spec)){
    if(db.snapshot()!=snap)return Status::error(ErrorCode::LockBusy,"teacher snapshot changed");
    report->rule_id=r.id;return Status::ok();
  }
  if(seeds.size()<2)return invalid("teacher procedure requires scoped primitive lineage");
  if(db.cognitive_record_ids(schema,version,snap).size()+
      db.cognitive_record_ids(schema,abstraction_version,snap).size()+
      db.cognitive_record_ids(schema,analogy_version,snap).size()>=hard_records)
    return invalid("record budget");
  CognitiveRule r;r.spec=std::move(spec);r.domain="teacher";r.teacher=true;
  r.teacher_source=proposal.source;
  for(const auto& seed:seeds)r.seed_ancestors.push_back(seed.id);
  uint32_t id=0;status=db.put_node_at_snapshot(rule_node(db,r),snap,&id);
  if(!status)return status;
  report->rule_id=id;report->created=true;
  return Status::ok();
}

Status ModelWorldScheduler::run_cognitive(GrapheneDB& db,
    const CognitiveOptions& opt,CognitiveReport* report) const {
  if(!report)return invalid("cognitive report required");
  *report={};
  if(!opt.max_epochs||opt.max_epochs>64||!opt.max_records||
     opt.max_records>hard_records||!opt.max_pair_checks||opt.max_pair_checks>1000000||
     !opt.max_new_rules||opt.max_new_rules>hard_records||
     !opt.max_factors||opt.max_factors>hard_factors||
     !opt.max_self_play_steps||opt.max_self_play_steps>1000000||
     !opt.max_analogy_checks||opt.max_analogy_checks>1000000)return invalid("invalid cognitive budget");
  if(auto mode=db.check_cognition_mode();!mode)return mode;
  for(size_t epoch=0;epoch<opt.max_epochs;++epoch){
    const auto snap=db.snapshot();
    report->examined_snapshot=snap;
    std::vector<CognitiveRule> active;
    auto s=FiberBundleBuilder().cognitive_rules(db,snap,opt.max_records,&active,&report->invalid_records);
    if(!s){report->stop_reason="record_or_read_error";return s;}
    // Re-examine prior acquired knowledge before deriving anything else.
    // An incomplete or failed independent challenge blocks this epoch rather
    // than silently treating a conditional derivation as established fact.
    DialecticEngine dwm(db);
    auto self_play=[&](const CognitiveSpec& spec){
      const auto remaining=opt.max_self_play_steps-report->self_play_steps;
      CognitiveSelfPlayReport result;
      if(remaining==0){
        result.budget_exhausted=true;result.reason="self-play step budget";
      }else result=dwm.self_play(active,spec,remaining);
      report->self_play_steps+=result.steps;
      report->rivals_tested+=result.rivals_tested;
      report->rivals_refuted+=result.rivals_refuted;
      if(result.first_counterexample&&(!report->first_counterexample||
          (report->first_counterexample->generated_rival&&!result.first_counterexample->generated_rival)))
        report->first_counterexample=result.first_counterexample;
      if(result.verdict==CognitiveVerdict::Refuted)++report->self_play_refuted;
      if(result.verdict==CognitiveVerdict::Inconclusive)++report->self_play_inconclusive;
      return result;
    };
    for(const auto& rule:active){
      if(rule.primitive)continue;
      ++report->reviewed_rules;
      auto review=self_play(rule.spec);
      if(review.verdict!=CognitiveVerdict::Equivalent){
        report->stop_reason=review.budget_exhausted?"self_play_budget":
            review.verdict==CognitiveVerdict::Refuted?"self_play_review_refuted":"self_play_inconclusive";
        return Status::ok();
      }
    }
    std::vector<CognitiveAbstraction> patterns;
    s=read_abstractions(db,snap,opt.max_records,active,&patterns,&report->invalid_abstractions);
    if(!s){report->stop_reason="record_or_read_error";return s;}
    const size_t count=db.cognitive_record_ids(schema,version,snap).size()+
        db.cognitive_record_ids(schema,abstraction_version,snap).size()+
        db.cognitive_record_ids(schema,analogy_version,snap).size();
    if(count>=opt.max_records||report->added+report->abstractions_added+report->analogies_added>=opt.max_new_rules){
      report->stop_reason="rule_budget";return Status::ok();
    }
    if(report->pair_checks>=opt.max_pair_checks){report->stop_reason="pair_budget";return Status::ok();}
    ++report->epochs;
    const size_t cap=std::min(opt.max_records-count,opt.max_new_rules-report->added-report->abstractions_added-report->analogies_added);
    auto proposed=HypoKoshEngine(db).propose_compositions(active,
        opt.max_pair_checks-report->pair_checks,cap,opt.max_factors);
    report->pair_checks+=proposed.pair_checks;
    report->proposed+=proposed.candidates.size();
    report->eligible_proofs+=proposed.eligible_proofs;
    // A partial scan cannot establish the best investigation. Do not publish
    // an arbitrary prefix or claim a fixed point when the scan is incomplete.
    if(proposed.pair_budget_exhausted){
      report->priority_scan_complete=false;
      report->stop_reason="pair_budget";return Status::ok();
    }
    std::map<uint32_t,const CognitiveRule*> by_id;
    for(const auto& r:active)by_id.emplace(r.id,&r);
    // Preflight the ranked batch before any writes. Budget exhaustion or an
    // inconclusive independent verifier cannot publish an unchecked prefix.
    std::vector<const CognitiveCandidate*> qualified;
    for(const auto& candidate:proposed.candidates){
      ++report->challenged;
      auto a=by_id.at(candidate.consumer),b=by_id.at(candidate.producer);
      if(!dwm.challenge_composition(*a,*b,candidate.spec).accepted){
        ++report->rejected;continue;
      }
      auto trial=self_play(candidate.spec);
      if(trial.verdict==CognitiveVerdict::Refuted){
        ++report->rejected;continue;
      }
      if(trial.verdict==CognitiveVerdict::Inconclusive){
        report->stop_reason=trial.budget_exhausted?"self_play_budget":"self_play_inconclusive";
        return Status::ok();
      }
      qualified.push_back(&candidate);
    }
    size_t accepted=0;
    uint64_t expected_snapshot=snap;
    for(const auto* selected:qualified){
      const auto& candidate=*selected;
      auto a=by_id.at(candidate.consumer),b=by_id.at(candidate.producer);
      CognitiveRule r;
      r.spec=candidate.spec;r.domain="composed";r.consumer=a->id;r.producer=b->id;
      s=db.put_node_at_snapshot(rule_node(db,r),expected_snapshot,nullptr);
      if(!s){report->stop_reason=s.code==ErrorCode::LockBusy?"snapshot_or_lock_busy":"write_error";return s;}
      if(!report->first_selected)report->first_selected=candidate;
      ++expected_snapshot;++accepted;++report->added;
    }
    if(proposed.proposal_budget_exhausted){report->stop_reason="rule_budget";return Status::ok();}
    if(!accepted&&proposed.candidates.empty()){
      // At rule closure, consolidate recurring computational patterns. All
      // active witnesses have already passed this epoch's independent review.
      auto learned=HypoKoshEngine(db).propose_abstractions(active,patterns,cap);
      for(const auto& a:learned){
        s=db.put_node_at_snapshot(abstraction_node(db,a),expected_snapshot,nullptr);
        if(!s){report->stop_reason=s.code==ErrorCode::LockBusy?"snapshot_or_lock_busy":"write_error";return s;}
        ++expected_snapshot;++report->abstractions_added;
      }
      if(!learned.empty())continue;
      if(opt.discover_analogies){
        std::vector<CognitiveRule> seeds;
        s=analogy_seeds(db,snap,opt.max_records,&seeds);if(!s)return s;
        auto batch=HypoKoshEngine(db).discover_analogies(seeds,opt.max_analogy_checks-report->analogy_checks);
        report->analogy_checks+=batch.checks;report->analogy_ambiguous=batch.ambiguous;
        report->analogy_refuted=batch.refuted;report->analogy_unsupported=batch.unsupported;
        if(batch.budget_exhausted){report->stop_reason="analogy_budget";return Status::ok();}
        std::vector<CognitiveAnalogy> existing;
        s=read_analogies(db,snap,batch,&existing,&report->invalid_analogies);if(!s)return s;
        std::set<ScopePair> known;for(const auto& a:existing)known.emplace(a.source_scope,a.target_scope);
        size_t published=0;
        for(const auto& a:batch.unique){
          if(known.count({a.source_scope,a.target_scope}))continue;
          if(published>=cap){report->stop_reason="rule_budget";return Status::ok();}
          s=db.put_node_at_snapshot(analogy_node(db,a),expected_snapshot,nullptr);
          if(!s){report->stop_reason=s.code==ErrorCode::LockBusy?"snapshot_or_lock_busy":"write_error";return s;}
          ++expected_snapshot;++published;++report->analogies_added;
        }
        if(published)continue;
      }
    }
    if(!accepted){
      // Rejections are not discoveries; do not falsely report a fixed point.
      report->quiescent=proposed.candidates.empty();
      report->stop_reason=report->quiescent?"fixed_point":"all_candidates_rejected";
      return Status::ok();
    }
  }
  report->stop_reason="epoch_budget";
  return Status::ok();
}
} // namespace graphene
