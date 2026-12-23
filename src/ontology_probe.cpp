#include "graphene/ontology_probe.hpp"
#include "ontology_evidence.hpp"
#include <algorithm>

namespace graphene {
std::string SemanticProbe::endpoint(uint32_t schema,uint32_t node) {
  return "s"+std::to_string(schema)+".n"+std::to_string(node);
}

ProbeResult SemanticProbe::evaluate(const GrapheneDB& db,const ProbeRequest& q) {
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
  auto yes = labels.schema.relations.definition("yes");
  auto no = labels.schema.relations.definition("no");
  if (!yes || !no || yes->symmetric || yes->transitive || no->symmetric || no->transitive ||
      yes->domain_types != yes->range_types || no->domain_types != yes->domain_types ||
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
      identities.emplace(answers.scope+":"+endpoint(h.schemas.back(),id),id);
  }
  result.cutoffs = {1,longest};
  std::set<std::pair<uint32_t,uint32_t>> answered;
  for (const auto& e : labels.active) {
    if (!checks) return exhausted();
    --checks;
    auto& relation = e.metadata.at("relation_id");
    if ((relation != "yes" && relation != "no") || sources.count(e.metadata.at("source_id")))
      return {};
    auto bind = [&](uint32_t id) -> std::optional<uint32_t> {
      auto node = db.get_node(id,snap);
      if (!node || node->content != h.predicates.back()) return {};
      auto it = identities.find(node->metadata.at("ontology.identity.v1"));
      if (it == identities.end()) return {};
      return it->second;
    };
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
  if (result.cutoffs.empty()) {
    result.state = ProbeState::Inconsistent;
  } else if (result.cutoffs.size() > 1) {
    result.state = ProbeState::NeedEvidence;
    result.question = *std::min_element(h.predictions.begin(),h.predictions.end(),
        [](const Trial& a,const Trial& b){ return a.premises.size() < b.premises.size(); });
  } else {
    result.state = ProbeState::Selected;
    for (const auto& t : h.predictions) {
      if (answered.count({t.from,t.to})) continue;
      if (result.positive.size()+result.negative.size() >= answers.max_results)
        return exhausted();
      (t.premises.size() <= result.cutoffs.front() ? result.positive : result.negative).push_back(t);
    }
  }
  if (db.snapshot() != snap) return {};
  return result;
}

bool SemanticProbe::replay(const GrapheneDB& db,const ProbeRequest& q,const ProbeResult& r) {
  return r.state != ProbeState::Invalid && r.state != ProbeState::Exhausted && evaluate(db,q) == r;
}
}  // namespace graphene
