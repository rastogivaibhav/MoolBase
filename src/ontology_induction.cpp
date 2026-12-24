#include "graphene/ontology_induction.hpp"
#include "ontology_evidence.hpp"
#include "induction_session.hpp"
#include "graphene/epistemic.hpp"

namespace graphene {
namespace {
using Pair = std::pair<uint32_t,uint32_t>;
using Links = std::set<Pair>;
using Facts = std::map<std::string,Links>;

// Require a unique body covering every example. Absence is never a denial.
bool fit(const Facts& facts,const InductionRequest& q,InductionBatch& out) {
  std::set<std::string> denials;
  for (const auto& [target,no] : q.targets) denials.insert(no);
  for (const auto& [target,no] : q.targets) {
    if (!facts.count(target) || !facts.count(no)) continue;
    const auto& yes = facts.at(target);
    if (yes.begin()->first == yes.rbegin()->first) continue;
    size_t matches = 0;
    for (const auto& [left,xs] : facts) {
      if (left == target || denials.count(left)) continue;
      for (const auto& [right,ys] : facts) {
        if (right == target || denials.count(right)) continue;
        Links hits;
        bool rejected = false;
        for (auto [x,y] : xs) {
          if (out.checks == q.evidence.max_checks) return false;
          ++out.checks;
          for (auto it = ys.lower_bound({y,0}); it != ys.end() && it->first == y; ++it) {
            Pair p{x,it->second};
            if (facts.at(no).count(p)) rejected = true;
            if (yes.count(p)) hits.insert(p);
          }
        }
        if (!rejected && hits == yes) {
          ++matches;
          out.rules[target] = {left,right};
        }
      }
    }
    if (matches != 1) out.rules.erase(target);
  }
  return true;
}

bool apply_rules(const Facts& facts,const InductionRequest& q,InductionBatch& out) {
  for (const auto& [target,body] : out.rules) {
    const auto& ys = facts.at(body.second);
    for (auto [x,y] : facts.at(body.first)) {
      if (out.checks == q.evidence.max_checks) return false;
      ++out.checks;
      for (auto it = ys.lower_bound({y,0}); it != ys.end() && it->first == y; ++it) {
        auto z = it->second;
        if (x == z || facts.at(target).count({x,z})) continue;
        if (facts.at(q.targets.at(target)).count({x,z})) {
          out.state = DiscoveryState::Invalid;
          return false;
        }
        out.predictions.emplace(target,x,z);
        if (out.predictions.size() > q.evidence.max_results) return false;
      }
    }
  }
  return true;
}
}  // namespace

static InductionBatch prepare(const GrapheneDB& db,const InductionRequest& q,Facts& facts,
                              const std::string* lookup = nullptr,
                              const Corroboration* policy = nullptr) {
  InductionBatch out;
  out.snapshot = db.snapshot();
  const auto& e = q.evidence;
  if (q.targets.empty() || q.targets.size() > 8 || e.max_checks > 2048 ||
      !e.max_checks || !e.max_results || e.max_results > 256 || e.max_slots > 4096) return out;
  std::set<std::string> names;
  for (const auto& [target,no] : q.targets)
    for (const auto* name : {&target,&no})
      if (name->empty() || name->size() > 128 || !names.insert(*name).second) return out;
  detail::Evidence evidence;
  out.state = detail::read_evidence(db,e,out.snapshot,evidence,true);
  if (out.state != DiscoveryState::Complete) return out;
  std::set<uint32_t> blocked;
  std::map<uint32_t,unsigned> sources;
  auto source_bit = [&](const Edge& edge) -> unsigned {
    if (!policy) return 3;
    auto id = edge.metadata.find("source_id");
    if (id == edge.metadata.end()) return 0;
    if (id->second == policy->primary) return 1;
    return id->second == policy->secondary ? 2 : 0;
  };
  if (lookup) {
    const auto definition = evidence.schema.relations.definition(*lookup);
    if (!definition || definition->id != *lookup || names.count(*lookup)) {
      out.state = DiscoveryState::Invalid;
      return out;
    }
    // read_evidence already applied the inclusive as-of filter. Reject the
    // whole key if any remaining observation lacks bounds or disagrees.
    std::map<uint32_t,uint32_t> values;
    for (const auto& edge : evidence.active) {
      if (edge.metadata.at("relation_id") != *lookup) continue;
      const auto bit = source_bit(edge);
      if (!bit) continue;
      if (policy) sources[edge.from] |= bit;
      TemporalValidity validity;
      if (!parse_temporal_validity(edge.metadata,&validity) ||
          !validity.valid_from || !validity.valid_until ||
          values.emplace(edge.from,edge.to).first->second != edge.to)
        blocked.insert(edge.from);
    }
  }
  for (const auto& edge : evidence.active) {
    if (lookup && edge.metadata.at("relation_id") == *lookup &&
        (blocked.count(edge.from) || (policy && (!source_bit(edge) || sources[edge.from] != 3))))
      continue;
    facts[edge.metadata.at("relation_id")].emplace(edge.from,edge.to);
    out.premises.push_back(edge.id);
  }
  if (!fit(facts,q,out)) {
    out.rules.clear();
    out.predictions.clear();
    out.state = DiscoveryState::Exhausted;
  }
  return out;
}

bool detail::InductionSession::advance(const GrapheneDB& db,const InductionRequest& q,size_t limit) {
  if (!limit || limit > 8) return false;
  if (result.round_sizes.empty()) result = prepare(db,q,facts);
  if (result.state != DiscoveryState::Complete) return false;
  const auto before = result.predictions.size();
  if (!apply_rules(facts,q,result)) {
    if (result.state == DiscoveryState::Complete) result.state = DiscoveryState::Exhausted;
    result.rules.clear();
    result.predictions.clear();
    result.round_sizes.clear();
    return false;
  }
  // Synchronous barrier: no target sees a sibling's output from this round.
  for (const auto& [target,x,y] : result.predictions) facts[target].emplace(x,y);
  result.round_sizes.push_back(result.predictions.size());
  result.saturated = before == result.predictions.size();
  return !result.saturated && result.round_sizes.size() < limit;
}

static InductionBatch constrained(const GrapheneDB& db,const InductionRequest& q,
                                  const std::string& lookup,const Corroboration* policy) {
  if (lookup.empty() || lookup.size() > 128) return {};
  Facts facts;
  auto out = prepare(db,q,facts,&lookup,policy);
  if (out.state != DiscoveryState::Complete) return out;
  std::erase_if(out.rules,[&](const auto& entry) {
    return entry.second.first != lookup && entry.second.second != lookup;
  });
  if (!apply_rules(facts,q,out)) {
    if (out.state == DiscoveryState::Complete) out.state = DiscoveryState::Exhausted;
    out.rules.clear();
    out.predictions.clear();
    return out;
  }
  out.round_sizes.push_back(out.predictions.size());
  out.saturated = out.predictions.empty();
  return out;
}

InductionBatch induce_dated(const GrapheneDB& db,const InductionRequest& q,const std::string& lookup) {
  return constrained(db,q,lookup,nullptr);
}

InductionBatch induce_corroborated(const GrapheneDB& db,const InductionRequest& q,
                                    const Corroboration& policy) {
  if (policy.primary.empty() || policy.secondary.empty() || policy.primary.size() > 1024 ||
      policy.secondary.size() > 1024 || policy.primary == policy.secondary) return {};
  return constrained(db,q,policy.lookup,&policy);
}

InductionBatch induce_rounds(const GrapheneDB& db,const InductionRequest& q,size_t limit) {
  detail::InductionSession session;
  while (session.advance(db,q,limit)) {}
  return std::move(session.result);
}

InductionBatch induce(const GrapheneDB& db,const InductionRequest& q) {
  return induce_rounds(db,q,1);
}
}  // namespace graphene
