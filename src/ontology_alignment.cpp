#include "graphene/ontology_alignment.hpp"
#include "ontology_paths.hpp"

namespace graphene {
namespace {
bool direct(const RelationDefinition& d) {
  return !d.transitive && !d.symmetric && !d.domain_types.empty() && d.domain_types == d.range_types;
}

bool select_order(const detail::Evidence& input,const AlignmentWorld& world,
                  size_t position,OrderHypothesis& result) {
  std::set<std::string> excluded;
  for (const auto& [name,no] : world.negatives) {
    if (name.size() > 128 || no.size() > 128 || world.negatives.count(no) ||
        !excluded.insert(no).second) return false;
    auto positive = input.schema.relations.definition(name);
    auto denial = input.schema.relations.definition(no);
    if (!positive || !denial || !direct(*positive) || !direct(*denial) ||
        positive->domain_types != denial->domain_types) return false;
  }

  std::map<std::string,std::set<uint32_t>> vertices;
  for (const auto& edge : input.active) {
    const auto& name = edge.metadata.at("relation_id");
    if (!excluded.count(name)) vertices[name].insert({edge.from,edge.to});
  }
  auto checks = world.request.max_checks;
  for (const auto& [name,nodes] : vertices) {
    auto definition = input.schema.relations.definition(name);
    if (!definition || !direct(*definition)) continue;
    // Full reachability is needed to exclude cycles. Never truncate a rival
    // property and thereby make a different predicate look unique.
    if (nodes.size() > 32) return false;
    auto it = world.negatives.find(name);
    auto negative = it == world.negatives.end() ? std::string{} : it->second;
    auto paths = detail::traverse(input,name,negative,nodes.size(),checks,world.request.max_results);
    if (!paths) return false;
    if (!paths->chain || paths->cycle || paths->opposed) continue;
    if (position < 2 && !paths->missing.empty()) continue;
    if (!result.predicates[position].empty()) return false;
    result.predicates[position] = name;
    for (const auto& e : input.active)
      if (e.metadata.at("relation_id") == name) result.evidence[position].push_back(e.id);
    if (position == 2) result.predictions = std::move(paths->missing);
  }
  return !result.predicates[position].empty();
}
}  // namespace

std::optional<OrderHypothesis> StructuralAlignment::propose(const GrapheneDB& db,
    const AlignmentRequest& request) {
  OrderHypothesis result;
  result.snapshot = db.snapshot();
  std::set<std::string> scopes;
  std::map<std::string,size_t> owners;
  for (size_t i = 0; i < request.worlds.size(); ++i) {
    const auto& world = request.worlds[i];
    const auto& q = world.request;
    if (q.scope.size() > 128 || q.as_of.size() > 64 || !scopes.insert(q.scope).second ||
        world.negatives.size() > 32 || !q.max_checks || q.max_checks > 4096 ||
        !q.max_results || q.max_results > 256 || !q.max_slots || q.max_slots > 4096) return {};
    if (i == 0) result.as_of = q.as_of;
    if (result.as_of != q.as_of) return {};
    detail::Evidence input;
    if (detail::read_evidence(db,q,result.snapshot,input,true) != DiscoveryState::Complete) return {};
    result.schemas[i] = input.schema.node;
    for (const auto& e : input.active)
      if (owners.emplace(e.metadata.at("source_id"),i).first->second != i) return {};
    if (!select_order(input,world,i,result)) return {};
  }
  if (db.snapshot() != result.snapshot) return {};
  return result;
}

bool StructuralAlignment::replay(const GrapheneDB& db,const AlignmentRequest& q,
                                 const OrderHypothesis& prior) {
  auto current = propose(db,q);
  return current && *current == prior;
}
}  // namespace graphene
