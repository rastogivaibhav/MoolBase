#include "graphene/ontology_induction.hpp"
#include "ontology_evidence.hpp"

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
        out.predictions.emplace(target,x,z);
        if (out.predictions.size() > q.evidence.max_results) return false;
      }
    }
  }
  return true;
}
}  // namespace

InductionBatch induce(const GrapheneDB& db,const InductionRequest& q) {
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
  Facts facts;
  for (const auto& edge : evidence.active) {
    facts[edge.metadata.at("relation_id")].emplace(edge.from,edge.to);
    out.premises.push_back(edge.id);
  }
  if (!fit(facts,q,out) || !apply_rules(facts,q,out)) {
    out.rules.clear();
    out.predictions.clear();
    out.state = DiscoveryState::Exhausted;
  }
  return out;
}
}  // namespace graphene
