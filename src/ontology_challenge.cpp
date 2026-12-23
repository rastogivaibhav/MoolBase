#include "graphene/ontology_challenge.hpp"
#include "ontology_evidence.hpp"

namespace graphene {
namespace {
using Pairs = std::map<std::pair<uint32_t,uint32_t>,uint32_t>;
using Facts = std::map<std::string,Pairs>;

Verdict judge(const std::vector<Trial>& trials) {
  bool missing = trials.empty();
  for (const auto& trial : trials) {
    if (trial.opposition) return Verdict::Refuted;
    if (!trial.confirmation) missing = true;
  }
  return missing ? Verdict::Unresolved : Verdict::Supported;
}

// Only directly asserted pairs may trigger or confirm a prediction.
// Count distinct ordered predictions, not duplicate paths or source rows.
bool evaluate(Property property, const Pairs& facts, const Pairs& negatives,
              size_t& remaining, std::vector<Trial>& trials) {
  std::set<std::pair<uint32_t,uint32_t>> seen;
  auto predict = [&](uint32_t a,uint32_t b,std::vector<uint32_t> ids) {
    if (a == b || !seen.emplace(a,b).second) return;
    Trial t{a,b,std::move(ids),{},{}};
    if (auto it = facts.find({a,b}); it != facts.end()) t.confirmation = it->second;
    if (auto it = negatives.find({a,b}); it != negatives.end()) t.opposition = it->second;
    trials.push_back(std::move(t));
  };
  for (const auto& [pair,id] : facts) {
    auto [a,b] = pair;
    if (!remaining) return false;
    --remaining;
    if (property == Property::Symmetric) predict(b,a,{id});
    else {
      for (auto it = facts.lower_bound({b,0}); it != facts.end() && it->first.first == b; ++it) {
        if (!remaining) return false;
        --remaining;
        predict(a,it->first.second,{id,it->second});
      }
    }
  }
  return true;
}
}  // namespace

bool detail::apply_supported(const ChallengeRequest& q,const ChallengeBatch& replay,
    const Evidence& target,size_t checks,size_t results,std::vector<Candidate>& out) {
  Facts facts;
  for (const auto& e : target.active)
    facts[e.metadata.at("relation_id")].emplace(std::make_pair(e.from,e.to),e.id);
  for (const auto& rule : replay.candidates) {
    if (rule.verdict != Verdict::Supported) continue;
    Candidate c;
    c.property = rule.property;
    c.predicate = rule.predicate;
    auto& trials = c.trials.back();
    if (!evaluate(c.property,facts[c.predicate],facts[q.negatives.at(c.predicate)],checks,trials)
        || trials.size() > results) return false;
    results -= trials.size();
    c.verdict = judge(trials);
    out.push_back(std::move(c));
  }
  return true;
}

ChallengeBatch DialecticEngine::challenge_properties(const ChallengeRequest& q) const {
  if (q.negatives.empty() || q.negatives.size() > 32) return {};
  std::set<std::string> denied;
  for (const auto& [name,no] : q.negatives)
    if (name.size() > 128 || no.size() > 128 || q.negatives.count(no) ||
        !denied.insert(no).second) return {};
  ChallengeBatch result;
  result.snapshot = db_.snapshot();
  std::array<Facts,3> inputs;
  std::array<size_t,3> remaining{};
  std::set<std::string> scopes;
  std::map<std::string,size_t> sources;
  std::string declarations;
  for (size_t i = 0; i < inputs.size(); ++i) {
    const auto& request = q.worlds[i];
    if (!scopes.insert(request.scope).second || request.as_of != q.worlds[0].as_of ||
        !request.max_checks || request.max_checks > 4096) return {};
    remaining[i] = request.max_checks;
    detail::Evidence evidence;
    result.state = detail::read_evidence(db_,request,result.snapshot,evidence);
    if (result.state != DiscoveryState::Complete) return result;
    result.schemas[i] = evidence.schema.node;
    auto schema = db_.get_node(evidence.schema.node,result.snapshot);
    if (!schema || (i && schema->content != declarations)) return {};
    declarations = schema->content;
    for (const auto& [name,no] : q.negatives) {
      auto pos = evidence.schema.relations.definition(name);
      auto neg = evidence.schema.relations.definition(no);
      if (!pos || !neg || pos->transitive || pos->symmetric || neg->transitive ||
          neg->symmetric || pos->domain_types != pos->range_types ||
          pos->domain_types != neg->domain_types || pos->range_types != neg->range_types) return {};
    }
    for (const auto& e : evidence.active) {
      const auto& name = e.metadata.at("relation_id");
      if (!q.negatives.count(name) && !denied.count(name)) continue;
      auto owner = sources.emplace(e.metadata.at("source_id"),i);
      if (owner.first->second != i) return {};
      inputs[i][name].emplace(std::make_pair(e.from,e.to),e.id);
    }
  }
  for (const auto& [name,no] : q.negatives) {
    for (auto property : {Property::Symmetric,Property::Transitive}) {
      Candidate c;
      c.predicate = name;
      c.property = property;
      for (size_t i = 0; i < inputs.size(); ++i) {
        if (!evaluate(property,inputs[i][name],inputs[i][no],remaining[i],c.trials[i])) {
          result.state = DiscoveryState::Exhausted;
          result.candidates.clear();
          return result;
        }
        const auto verdict = judge(c.trials[i]);
        if (i < 2 && verdict != Verdict::Supported) break;
        if (i == 2) {
          c.verdict = verdict;
          result.candidates.push_back(std::move(c));
        }
      }
    }
  }
  if (result.snapshot != db_.snapshot()) return {};
  return result;
}
}  // namespace graphene
