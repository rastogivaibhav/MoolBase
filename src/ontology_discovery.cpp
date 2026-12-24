#include "ontology_evidence.hpp"
#include "graphene/epistemic.hpp"
#include <tuple>

namespace graphene {
DiscoveryState detail::read_evidence(const GrapheneDB& db, const DiscoveryRequest& request,
    uint64_t snap, Evidence& out, bool reject_self) {
  Rfc3339Instant time;
  if (!request.max_slots || request.max_slots > 65536 || request.as_of.size() > 64 ||
      !parse_rfc3339(request.as_of,&time)) return DiscoveryState::Invalid;
  auto schema = OntologyRegistry::load(db,request.scope,snap);
  if (!schema || schema->number != request.revision) return DiscoveryState::Invalid;
  const auto slots = db.cognitive_edge_slots();
  if (slots > request.max_slots) return DiscoveryState::Exhausted;
  const auto key = std::to_string(schema->node);
  for (uint32_t i = 0; i < slots; ++i) {
    auto edge = db.get_edge(i,snap);
    if (!edge || edge->metadata["cognition.schema_node.v1"] != key) continue;
    TemporalValidity interval;
    if (!parse_temporal_validity(edge->metadata,&interval)) return DiscoveryState::Invalid;
    if (!valid_at(interval,time)) continue;
    if (out.active.size() == 256) return DiscoveryState::Exhausted;
    const auto& predicate = edge->metadata["relation_id"];
    if (edge->from == edge->to && reject_self) return DiscoveryState::Invalid;
    if (edge->from == edge->to) continue;
    auto witness = SemanticDeduction::prove(db,request.scope,request.revision,request.as_of,
                                           {i},edge->from,predicate,edge->to);
    if (!witness || witness->snapshot != snap) return DiscoveryState::Invalid;
    out.active.push_back(std::move(*edge));
  }
  out.schema = std::move(*schema);
  return DiscoveryState::Complete;
}

DiscoveryBatch HypoKoshEngine::discover_semantics(const DiscoveryRequest& q) const {
  if (!q.max_checks || q.max_checks > 4096 || !q.max_results || q.max_results > 256) return {};
  DiscoveryBatch result;
  const auto snap = result.snapshot = db_.snapshot();
  detail::Evidence input;
  result.state = detail::read_evidence(db_,q,snap,input);
  if (result.state != DiscoveryState::Complete) return result;

  using Claim = std::tuple<uint32_t,std::string,uint32_t,std::string>;
  std::map<Claim,std::vector<uint32_t>> candidates;
  std::map<std::string,std::vector<uint32_t>> groups;
  std::map<std::string,std::set<uint32_t>> vertices;
  std::set<Claim> known;
  std::map<uint32_t,uint32_t> incident;
  for (const auto& e : input.active) {
    auto& name = e.metadata.at("relation_id");
    groups[name].push_back(e.id);
    vertices[name].insert({e.from,e.to});
    incident.emplace(e.from,e.id);
    incident.emplace(e.to,e.id);
    known.emplace(e.from,name,e.to,"");
  }
  auto exhausted = [&] {
    DiscoveryBatch failure;
    failure.snapshot = snap;
    failure.state = DiscoveryState::Exhausted;
    failure.checks = result.checks;
    return failure;
  };
  auto offer = [&](Claim claim, const std::vector<uint32_t>& ids) {
    if (!known.count(claim)) candidates.try_emplace(std::move(claim),ids);
    return candidates.size() <= q.max_checks;
  };
  for (auto [id,edge] : incident) {
    auto node = db_.get_node(id,snap);
    if (!node) return {};
    const auto& type = node->metadata.at("entity_type");
    for (const auto& parent : input.schema.ancestors.at(type))
      if (parent != type && !offer({id,"",id,parent},{edge})) return exhausted();
  }
  for (const auto& e : input.active) {
    auto d = input.schema.relations.definition(e.metadata.at("relation_id"));
    if (!d) return {};
    if (d->symmetric && !offer({e.to,d->id,e.from,""},{e.id})) return exhausted();
    for (const auto& inverse : d->inverse_aliases)
      if (!offer({e.to,inverse,e.from,""},{e.id})) return exhausted();
  }
  for (const auto& [name,ids] : groups) {
    if (!input.schema.relations.definition(name)->transitive) continue;
    for (auto a : vertices.at(name)) for (auto b : vertices.at(name))
      if (a != b && !offer({a,name,b,""},ids)) return exhausted();
  }
  for (const auto& [claim,ids] : candidates) {
    const auto& [a,name,b,type] = claim;
    ++result.checks;
    auto p = SemanticDeduction::prove(db_,q.scope,q.revision,q.as_of,ids,a,name,b,type);
    if (!p) continue;
    if (p->snapshot != snap || !SemanticDeduction::replay(db_,*p,q.as_of)) return {};
    if (result.proofs.size() == q.max_results) return exhausted();
    ModelWorldNode node;
    node.type = ModelWorldNodeType::Hypothesis;
    node.statement = std::to_string(a) + " " +
        (name.empty() ? "is_a " + type : name + " " + std::to_string(b));
    node.metadata = {{"scope",q.scope},{"revision",std::to_string(q.revision)},{"as_of",q.as_of}};
    node.evidence_edges = p->premises;
    if (!result.world.add(node,"replayed conditional proof")) return {};
    result.proofs.push_back(std::move(*p));
  }
  if (db_.snapshot() != snap || !result.world.audit().empty()) return {};
  return result;
}
}  // namespace graphene
