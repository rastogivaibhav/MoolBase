#include "graphene/ontology_paths.hpp"
#include "ontology_paths.hpp"
#include <queue>

namespace graphene {
// Search stored assertions only. Ordered adjacency breaks shortest-path ties.
std::optional<detail::Paths> detail::traverse(const Evidence& evidence,const std::string& name,
    const std::string& negative,size_t hops,size_t& checks,size_t results) {
  Paths out;
  std::map<uint32_t,std::map<uint32_t,uint32_t>> graph;
  std::set<std::pair<uint32_t,uint32_t>> denied;
  for (const auto& edge : evidence.active) {
    const auto& id = edge.metadata.at("relation_id");
    if (id == name) graph[edge.from].emplace(edge.to,edge.id);
    if (id == negative) denied.emplace(edge.from,edge.to);
  }
  for (const auto& entry : graph) {
    const auto root = entry.first;
    std::queue<uint32_t> queue;
    std::map<uint32_t,std::vector<uint32_t>> paths;
    paths[root] = {};
    queue.push(root);
    while (!queue.empty()) {
      auto from = queue.front();
      queue.pop();
      const auto& path = paths.at(from);
      if (path.size() == hops || !graph.count(from)) continue;
      for (auto [to,id] : graph.at(from)) {
        if (!checks) return {};
        --checks;
        if (to == root) { out.cycle = true; continue; }
        if (!path.empty()) out.chain = true;
        if (denied.count({root,to})) out.opposed = true;
        if (paths.count(to)) continue;
        auto& next = paths[to];
        next = path;
        next.push_back(id);
        queue.push(to);
        if (next.size() == 1) continue;
        if (out.missing.size() >= results) return {};
        out.missing.push_back({root,to,next,{},{}});
      }
    }
  }
  return out;
}

std::optional<PathForecast> ConditionalPaths::predict(const GrapheneDB& db,const PathRequest& q) {
  const auto& target = q.fresh ? *q.fresh : q.challenge.worlds.back();
  if (q.hops < 2 || q.hops > 32 || q.predicate.size() > 128 ||
      !q.challenge.negatives.count(q.predicate) || !target.max_results || target.max_results > 256 ||
      !target.max_checks || target.max_checks > 4096) return {};
  PathForecast result;
  result.snapshot = db.snapshot();
  result.predicate = q.predicate;
  result.as_of = target.as_of;
  auto eligible = [&](const std::vector<Candidate>& candidates) {
    for (const auto& c : candidates)
      if (c.predicate == q.predicate && c.property == Property::Transitive &&
          c.verdict != Verdict::Refuted) return true;
    return false;
  };
  const auto& negative = q.challenge.negatives.at(q.predicate);
  if (q.fresh) {
    auto active = OntologyMemory::forecast(db,q.challenge,target);
    if (!active || active->snapshot != result.snapshot || !eligible(active->candidates)) return {};
    result.memory = active->memory_node;
    result.schemas = active->training_schemas;
  } else {
    auto active = DialecticEngine(db).challenge_properties(q.challenge);
    if (active.state != DiscoveryState::Complete || active.snapshot != result.snapshot ||
        !eligible(active.candidates)) return {};
    result.schemas = active.schemas;
    // O5 challenges conclusions. Also veto disputed training premises.
    for (size_t i = 0; i < 2; ++i) {
      const auto& w = q.challenge.worlds[i];
      detail::Evidence evidence;
      if (detail::read_evidence(db,w,result.snapshot,evidence) != DiscoveryState::Complete) return {};
      auto checks = w.max_checks;
      auto validation = detail::traverse(evidence,q.predicate,negative,2,checks,256);
      if (!validation || validation->opposed || !validation->missing.empty()) return {};
    }
  }
  detail::Evidence evidence;
  if (detail::read_evidence(db,target,result.snapshot,evidence) != DiscoveryState::Complete) return {};
  result.target_schema = evidence.schema.node;
  auto checks = target.max_checks;
  auto paths = detail::traverse(evidence,q.predicate,negative,q.hops,checks,target.max_results);
  if (!paths || paths->opposed || db.snapshot() != result.snapshot) return {};
  result.predictions = std::move(paths->missing);
  return result;
}

bool ConditionalPaths::replay(const GrapheneDB& db,const PathRequest& q,const PathForecast& prior) {
  auto current = predict(db,q);
  return current && *current == prior;
}
}  // namespace graphene
