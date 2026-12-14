#include "graphene/cognitive.hpp"
#include "graphene/model_world.hpp"
#include "graphene/hypokosh.hpp"

#include <algorithm>
#include <charconv>
#include <map>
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
  if(kind!="seed"&&kind!="derived")return false;
  r.id=n.id;r.primitive=kind=="seed";
  r.spec.scope=get("cognition.scope");r.spec.output=get("cognition.output");
  const auto encoded=get("cognition.factors");
  if(encoded.size()>hard_factors*129)return false;
  std::istringstream stream(encoded);std::string factor;
  while(stream>>factor)r.spec.factors.push_back(factor);
  if(join(r.spec.factors)!=encoded||!valid(r.spec))return false;
  r.domain=get("cognition.domain");
  if(!token(r.domain))return false;
  if(r.primitive) {
    if(!get("cognition.consumer").empty()||!get("cognition.producer").empty())return false;
    r.seed_ancestors={r.id};return true;
  }
  return parse_id(get("cognition.consumer"),r.consumer)&&
    parse_id(get("cognition.producer"),r.producer)&&
    r.consumer<r.id&&r.producer<r.id&&r.consumer!=r.producer;
}
Status write(GrapheneDB& db,const CognitiveRule& r,uint32_t* id) {
  NodeInput n;
  n.content="Conditional product: "+r.spec.output+" = "+join(r.spec.factors);
  n.vector.assign(db.dimension(),0.0f);
  n.metadata={{schema,version},{"cognition.kind",r.primitive?"seed":"derived"},
    {"cognition.scope",r.spec.scope},{"cognition.output",r.spec.output},
    {"cognition.factors",join(r.spec.factors)},{"cognition.domain",r.domain}};
  if(!r.primitive){
    n.metadata["cognition.consumer"]=std::to_string(r.consumer);
    n.metadata["cognition.producer"]=std::to_string(r.producer);
  }
  return db.put_node(n,id);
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

Status FiberBundleBuilder::cognitive_rules(const GrapheneDB& db,uint64_t snap,
    size_t max_records,std::vector<CognitiveRule>* out,size_t* invalid_records) const {
  if(!out||!invalid_records)return invalid("cognitive output required");
  out->clear();*invalid_records=0;
  if(!db.is_open())return Status::error(ErrorCode::NotOpen,"database closed");
  if(max_records==0||max_records>hard_records)return invalid("invalid record budget");
  const auto current=db.snapshot();
  if(snap==kInfVersion)snap=current;
  if(snap>current)return invalid("future cognitive snapshot");
  auto ids=db.metadata_search(schema,version,snap);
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
  std::map<uint32_t,CognitiveRule> active;
  const DialecticEngine dialectic(db);
  for(auto& r:parsed){
    if(r.primitive){
      if(ambiguous.count(output_key(r.spec))){++*invalid_records;continue;}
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

CognitiveProposalBatch HypoKoshEngine::propose_compositions(
    const std::vector<CognitiveRule>& rules,size_t max_pair_checks,
    size_t max_candidates,size_t max_factors) const {
  CognitiveProposalBatch report;
  std::set<Key> known;
  for(const auto& r:rules)known.insert(key(r.spec));
  for(const auto& a:rules)for(const auto& b:rules){
    if(report.pair_checks>=max_pair_checks){report.pair_budget_exhausted=true;return report;}
    ++report.pair_checks;
    if(a.id==b.id||a.spec.scope!=b.spec.scope)continue;
    auto factor=std::find(a.spec.factors.begin(),a.spec.factors.end(),b.spec.output);
    if(factor==a.spec.factors.end())continue;
    if(a.spec.factors.size()-1+b.spec.factors.size()>max_factors)continue;
    CognitiveSpec next=a.spec;
    next.factors.erase(next.factors.begin()+std::distance(a.spec.factors.begin(),factor));
    next.factors.insert(next.factors.end(),b.spec.factors.begin(),b.spec.factors.end());
    std::sort(next.factors.begin(),next.factors.end());
    if(!valid(next)||known.count(key(next)))continue;
    if(report.candidates.size()>=max_candidates){report.proposal_budget_exhausted=true;return report;}
    known.insert(key(next));
    report.candidates.push_back({std::move(next),a.id,b.id});
  }
  return report;
}

Status ModelWorldScheduler::add_cognitive_seed(GrapheneDB& db,CognitiveSpec spec,
    std::string domain,uint32_t* out_id) const {
  std::sort(spec.factors.begin(),spec.factors.end());
  if(!valid(spec)||!token(domain))return invalid("invalid seed");
  std::vector<CognitiveRule> active;size_t bad=0;
  auto s=FiberBundleBuilder().cognitive_rules(db,db.snapshot(),hard_records,&active,&bad);
  if(!s)return s;
  // Conflicting or malformed historical records require an operator review,
  // except that inactive derived records may survive ordinary retirement.
  // Read all current seeds, including those excluded by replay.
  for(auto id:db.metadata_search(schema,version)){
    auto node=db.get_node(id);CognitiveRule r;
    if(!node||!parse(*node,r))return invalid("malformed cognitive record");
    if(!r.primitive||output_key(r.spec)!=output_key(spec))continue;
    if(r.spec.factors!=spec.factors)return invalid("conflicting primitive definition");
    if(out_id)*out_id=r.id;
    return Status::ok();
  }
  if(db.metadata_search(schema,version).size()>=hard_records)return invalid("record budget");
  CognitiveRule r;r.spec=std::move(spec);r.domain=std::move(domain);r.primitive=true;
  return write(db,r,out_id);
}

Status ModelWorldScheduler::run_cognitive(GrapheneDB& db,
    const CognitiveOptions& opt,CognitiveReport* report) const {
  if(!report)return invalid("cognitive report required");
  *report={};
  if(!opt.max_epochs||opt.max_epochs>64||!opt.max_records||
     opt.max_records>hard_records||!opt.max_pair_checks||opt.max_pair_checks>1000000||
     !opt.max_new_rules||opt.max_new_rules>hard_records||
     !opt.max_factors||opt.max_factors>hard_factors)return invalid("invalid cognitive budget");
  if(!db.is_open())return Status::error(ErrorCode::NotOpen,"database closed");
  for(size_t epoch=0;epoch<opt.max_epochs;++epoch){
    const auto snap=db.snapshot();
    std::vector<CognitiveRule> active;
    auto s=FiberBundleBuilder().cognitive_rules(db,snap,opt.max_records,&active,&report->invalid_records);
    if(!s){report->stop_reason="record_or_read_error";return s;}
    const size_t count=db.metadata_search(schema,version,snap).size();
    if(count>=opt.max_records||report->added>=opt.max_new_rules){
      report->stop_reason="rule_budget";return Status::ok();
    }
    if(report->pair_checks>=opt.max_pair_checks){report->stop_reason="pair_budget";return Status::ok();}
    ++report->epochs;
    const size_t cap=std::min(opt.max_records-count,opt.max_new_rules-report->added);
    auto proposed=HypoKoshEngine(db).propose_compositions(active,
        opt.max_pair_checks-report->pair_checks,cap,opt.max_factors);
    report->pair_checks+=proposed.pair_checks;
    report->proposed+=proposed.candidates.size();
    std::map<uint32_t,const CognitiveRule*> by_id;
    for(const auto& r:active)by_id.emplace(r.id,&r);
    size_t accepted=0;
    uint64_t expected_snapshot=snap;
    for(const auto& candidate:proposed.candidates){
      ++report->challenged;
      auto a=by_id.at(candidate.consumer),b=by_id.at(candidate.producer);
      if(!DialecticEngine(db).challenge_composition(*a,*b,candidate.spec).accepted){
        ++report->rejected;continue;
      }
      // This is a diagnostic guard, not an atomic CAS. Exclusive access is a
      // required precondition; normal concurrent ingestion is not supported.
      if(db.snapshot()!=expected_snapshot){report->stop_reason="snapshot_changed";return invalid("concurrent cognitive modification");}
      CognitiveRule r;
      r.spec=candidate.spec;r.domain="composed";r.consumer=a->id;r.producer=b->id;
      s=write(db,r,nullptr);
      if(!s){report->stop_reason="write_error";return s;}
      ++expected_snapshot;++accepted;++report->added;
    }
    if(proposed.pair_budget_exhausted){report->stop_reason="pair_budget";return Status::ok();}
    if(proposed.proposal_budget_exhausted){report->stop_reason="rule_budget";return Status::ok();}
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
