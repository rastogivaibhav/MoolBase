#include "graphene/ontology_probe.hpp"
#include "ontology_evidence.hpp"
#include <algorithm>
#include <charconv>
#include <string_view>

namespace graphene {
std::string SemanticProbe::endpoint(uint32_t schema,uint32_t node) {
  return "s"+std::to_string(schema)+".n"+std::to_string(node);
}

namespace {
struct Reading {
  int64_t low{}, high{};
  uint32_t edge{};
};

bool integer(std::string_view text,int64_t& value) {
  if (text.empty() || text.size() > 20) return false;
  const auto end = text.data()+text.size();
  auto parsed = std::from_chars(text.data(),end,value);
  return parsed.ec == std::errc{} && parsed.ptr == end;
}

struct Measurements {
  std::map<uint32_t,Reading> points, windows;

  bool add(const GrapheneDB& db,uint64_t snap,const Edge& edge,uint32_t entity) {
    const auto& relation = edge.metadata.at("relation_id");
    auto node = db.get_node(edge.to,snap);
    if (!node) return false;
    std::string_view text = node->content;
    Reading r;
    r.edge = edge.id;
    if (relation == "point") {
      if (!integer(text,r.low)) return false;
      r.high = r.low;
    } else if (relation == "window") {
      auto comma = text.find(',');
      if (comma == text.npos || !integer(text.substr(0,comma),r.low) ||
          !integer(text.substr(comma+1),r.high) || r.low > r.high) return false;
    } else return false;
    auto& readings = relation == "point" ? points : windows;
    const auto& stored = readings.emplace(entity,r).first->second;
    return stored.low == r.low && stored.high == r.high;
  }

  std::optional<bool> lookup(const Trial& trial,std::vector<uint32_t>& evidence) const {
    auto w = windows.find(trial.from), p = points.find(trial.to);
    if (w == windows.end() || p == points.end()) return {};
    evidence.insert(evidence.end(),{w->second.edge,p->second.edge});
    return w->second.low <= p->second.low && p->second.low <= w->second.high;
  }
};

// A zero question limit selects the original binary O12 contract.
ProbeResult evaluate_family(const GrapheneDB& db,const ProbeRequest& q,size_t limit,
                            bool measured = false,AuditResult* audit = nullptr) {
  const auto snap = db.snapshot();
  const auto& answers = q.answers;
  if (answers.scope.size() > 128 || !answers.max_slots || answers.max_slots > 4096 ||
      !answers.max_checks || answers.max_checks > 4096 || !answers.max_results ||
      answers.max_results > 256) return {};
  auto hypothesis = StructuralAlignment::propose(db,q.alignment);
  if (!hypothesis || hypothesis->snapshot != snap || hypothesis->predictions.empty() ||
      answers.as_of != hypothesis->as_of) return {};
  auto exhausted = [&] {
    ProbeResult r;
    r.state = db.snapshot() == snap ? ProbeState::Exhausted : ProbeState::Invalid;
    r.snapshot = snap;
    return r;
  };
  std::set<std::string> sources;
  for (const auto& world : q.alignment.worlds) {
    if (answers.scope == world.request.scope) return {};
    detail::Evidence active;
    if (detail::read_evidence(db,world.request,snap,active,true) != DiscoveryState::Complete)
      return {};
    for (const auto& e : active.active) sources.insert(e.metadata.at("source_id"));
  }
  detail::Evidence labels;
  const auto state = detail::read_evidence(db,answers,snap,labels,true);
  if (state == DiscoveryState::Exhausted) return exhausted();
  if (state != DiscoveryState::Complete) return {};
  auto yes = labels.schema.relations.definition(measured ? "point" : "yes");
  auto no = labels.schema.relations.definition(measured ? "window" : "no");
  if (!yes || !no || yes->symmetric || yes->transitive || no->symmetric || no->transitive ||
      (!measured && yes->domain_types != yes->range_types) || no->domain_types != yes->domain_types ||
      no->range_types != yes->range_types) return {};

  ProbeResult result;
  result.snapshot = snap;
  result.hypothesis = std::move(*hypothesis);
  result.answer_schema = labels.schema.node;
  const auto& h = result.hypothesis;
  auto checks = answers.max_checks;
  std::map<std::string,uint32_t> identities;
  std::map<std::pair<uint32_t,uint32_t>,size_t> distances;
  size_t longest = 1;
  for (const auto& t : h.predictions) {
    if (!checks) return exhausted();
    --checks;
    longest = std::max(longest,t.premises.size());
    distances[{t.from,t.to}] = t.premises.size();
    for (auto id : {t.from,t.to})
      identities.emplace(answers.scope+":"+SemanticProbe::endpoint(h.schemas.back(),id),id);
  }
  if (limit) {
    for (size_t k = 1; k <= longest; ++k) result.cutoffs.push_back(k);
  } else result.cutoffs = {1,longest};
  std::set<std::pair<uint32_t,uint32_t>> answered;
  Measurements readings;
  if (measured) {
    for (auto id : h.evidence.back()) {
      auto edge = db.get_edge(id,snap);
      if (!edge) return {};
      for (auto node : {edge->from,edge->to})
        identities.emplace(answers.scope+":"+SemanticProbe::endpoint(h.schemas.back(),node),node);
    }
  }
  for (const auto& e : labels.active) {
    if (!checks) return exhausted();
    --checks;
    auto& relation = e.metadata.at("relation_id");
    if ((!measured && relation != "yes" && relation != "no") || sources.count(e.metadata.at("source_id")))
      return {};
    auto bind = [&](uint32_t id) -> std::optional<uint32_t> {
      auto node = db.get_node(id,snap);
      if (!node || node->content != h.predicates.back()) return {};
      auto it = identities.find(node->metadata.at("ontology.identity.v1"));
      if (it == identities.end()) return {};
      return it->second;
    };
    if (measured) {
      auto entity = bind(e.from);
      if (!entity || !readings.add(db,snap,e,*entity)) return {};
      continue;
    }
    auto a = bind(e.from), b = bind(e.to);
    if (!a || !b) return {};
    auto pair = std::make_pair(*a,*b);
    if (!distances.count(pair)) return {};
    answered.insert(pair);
    result.answer_edges.push_back(e.id);
    std::erase_if(result.cutoffs,[&](size_t k) {
      return (distances.at(pair) <= k) != (relation == "yes");
    });
  }
  while (measured && result.cutoffs.size() > 1 && answered.size() < limit) {
    if (!checks) return exhausted();
    --checks;
    const auto split = result.cutoffs[result.cutoffs.size()/2];
    auto it = std::find_if(h.predictions.begin(),h.predictions.end(),
        [&](const Trial& t){ return t.premises.size() == split; });
    if (it == h.predictions.end()) return {};
    auto value = readings.lookup(*it,result.answer_edges);
    if (!value) break;
    answered.emplace(it->from,it->to);
    std::erase_if(result.cutoffs,[&](size_t k){ return (split <= k) != *value; });
  }
  if (result.cutoffs.empty()) {
    result.state = ProbeState::Inconsistent;
  } else if (result.cutoffs.size() > 1) {
    result.state = ProbeState::NeedEvidence;
    if (limit) {
      if (answered.size() >= limit) return exhausted();
      // At this distance the two possible answers divide the surviving
      // cutoffs into equal groups (up to one). Never inspect the oracle.
      const auto split = result.cutoffs[result.cutoffs.size()/2];
      auto it = std::find_if(h.predictions.begin(),h.predictions.end(),
          [&](const Trial& t){ return t.premises.size() == split; });
      if (it == h.predictions.end()) return {};
      result.question = *it;
    } else {
      result.question = *std::min_element(h.predictions.begin(),h.predictions.end(),
          [](const Trial& a,const Trial& b){ return a.premises.size() < b.premises.size(); });
    }
  } else {
    result.state = ProbeState::Selected;
    for (const auto& t : h.predictions) {
      if (answered.count({t.from,t.to})) continue;
      if (result.positive.size()+result.negative.size() >= answers.max_results)
        return exhausted();
      (t.premises.size() <= result.cutoffs.front() ? result.positive : result.negative).push_back(t);
    }
  }
  if (audit && result.state == ProbeState::Selected) {
    // Recheck every unqueried pair. No comparison can change the fit.
    // Collect diagnostics locally so a failed budget cannot leak a prefix.
    std::vector<MeasurementCheck> verified;
    bool conflict = false;
    for (const auto& t : h.predictions) {
      if (answered.count({t.from,t.to})) continue;
      if (!checks) return exhausted();
      --checks;
      MeasurementCheck check{t,t.premises.size() <= result.cutoffs.front(),{},{}};
      check.observed = readings.lookup(t,check.edges);
      if (!check.observed) {
        if (!result.question) result.question = t;
      } else if (*check.observed != check.predicted) conflict = true;
      verified.push_back(std::move(check));
    }
    if (conflict || result.question) {
      result.positive.clear();
      result.negative.clear();
      if (conflict) {
        result.state = ProbeState::Inconsistent;
        result.cutoffs.clear();
        result.question.reset();
      } else result.state = ProbeState::NeedEvidence;
    }
    if (db.snapshot() != snap) return {};
    audit->checks = std::move(verified);
    return result;
  }
  if (db.snapshot() != snap) return {};
  return result;
}

}  // namespace

ProbeResult SemanticProbe::evaluate(const GrapheneDB& db,const ProbeRequest& q) {
  return evaluate_family(db,q,0);
}

AuditResult MeasurementAudit::evaluate(const GrapheneDB& db,const AdaptiveRequest& q) {
  AuditResult report;
  if (q.max_questions && q.max_questions <= 32)
    report.decision = evaluate_family(db,q.input,q.max_questions,true,&report);
  return report;
}

bool MeasurementAudit::replay(const GrapheneDB& db,const AdaptiveRequest& q,const AuditResult& r) {
  return r.decision.state != ProbeState::Invalid && r.decision.state != ProbeState::Exhausted &&
         evaluate(db,q) == r;
}

ProbeResult MeasurementProbe::evaluate(const GrapheneDB& db,const AdaptiveRequest& q) {
  if (!q.max_questions || q.max_questions > 32) return {};
  return evaluate_family(db,q.input,q.max_questions,true);
}

bool MeasurementProbe::replay(const GrapheneDB& db,const AdaptiveRequest& q,const ProbeResult& r) {
  return r.state != ProbeState::Invalid && r.state != ProbeState::Exhausted && evaluate(db,q) == r;
}

ProbeResult AdaptiveProbe::evaluate(const GrapheneDB& db,const AdaptiveRequest& q) {
  if (!q.max_questions || q.max_questions > 32) return {};
  return evaluate_family(db,q.input,q.max_questions);
}

bool AdaptiveProbe::replay(const GrapheneDB& db,const AdaptiveRequest& q,const ProbeResult& r) {
  return r.state != ProbeState::Invalid && r.state != ProbeState::Exhausted && evaluate(db,q) == r;
}

bool SemanticProbe::replay(const GrapheneDB& db,const ProbeRequest& q,const ProbeResult& r) {
  return r.state != ProbeState::Invalid && r.state != ProbeState::Exhausted && evaluate(db,q) == r;
}
}  // namespace graphene
