#include "graphene/cognitive.hpp"
#include "graphene/model_world.hpp"
#include "graphene/hypokosh.hpp"

#include <algorithm>
#include <charconv>
#include <map>
#include <iterator>
#include <functional>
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
NodeInput rule_node(GrapheneDB& db,const CognitiveRule& r) {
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
  for(auto id:db.metadata_search(schema,version,snap)){
    auto node=db.get_node(id,snap);CognitiveRule r;
    if(!node||!parse(*node,r))return invalid("malformed cognitive record");
    if(!r.primitive||output_key(r.spec)!=output_key(spec))continue;
    if(r.spec.factors!=spec.factors)return invalid("conflicting primitive definition");
    if(out_id)*out_id=r.id;
    return Status::ok();
  }
  if(db.metadata_search(schema,version,snap).size()>=hard_records)return invalid("record budget");
  CognitiveRule r;r.spec=std::move(spec);r.domain=std::move(domain);r.primitive=true;
  return db.put_node_at_snapshot(rule_node(db,r),snap,out_id);
}

Status ModelWorldScheduler::run_cognitive(GrapheneDB& db,
    const CognitiveOptions& opt,CognitiveReport* report) const {
  if(!report)return invalid("cognitive report required");
  *report={};
  if(!opt.max_epochs||opt.max_epochs>64||!opt.max_records||
     opt.max_records>hard_records||!opt.max_pair_checks||opt.max_pair_checks>1000000||
     !opt.max_new_rules||opt.max_new_rules>hard_records||
     !opt.max_factors||opt.max_factors>hard_factors||
     !opt.max_self_play_steps||opt.max_self_play_steps>1000000)return invalid("invalid cognitive budget");
  if(!db.is_open())return Status::error(ErrorCode::NotOpen,"database closed");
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
