#include "graphene/semantic_deduction.hpp"
#include "graphene/epistemic.hpp"
#include "graphene/fiber_bundle.hpp"

#include <algorithm>
#include <queue>

namespace graphene {
namespace {
void cite(SemanticProof& p, Edge& e) {
  p.premises.push_back(e.id);
  p.sources.push_back(e.metadata.at("source_id"));
  p.valid_from.push_back(e.metadata["valid_from"]);
  p.valid_until.push_back(e.metadata["valid_until"]);
}

bool classify(const OntologyRevision& r, std::string name, SemanticProof& p) {
  if (!r.ancestors.at(name).count(p.type)) return false;
  p.classes.push_back(name);
  p.rules.push_back("instance");
  while (name != p.type) {
    const auto& parents = r.parents.at(name);
    auto next = std::find_if(parents.begin(),parents.end(),
        [&](const auto& parent){ return r.ancestors.at(parent).count(p.type); });
    if (next == parents.end()) return false;
    name = *next;
    p.classes.push_back(name);
    p.rules.push_back("subclass");
  }
  return true;
}

std::optional<SemanticProof> derive(const GrapheneDB& db, uint64_t snap,
    const std::string& scope, uint32_t revision, const std::string& as_of,
    const std::vector<uint32_t>& evidence, uint32_t subject, const std::string& predicate,
    uint32_t object, const std::string& type) {
  Rfc3339Instant instant;
  if (as_of.size() > 64 || !parse_rfc3339(as_of,&instant) || evidence.empty() ||
      evidence.size() > 256 || predicate.size() > 128 || type.size() > 128 ||
      predicate.empty() == type.empty()) return {};
  auto r = OntologyRegistry::load(db,scope,snap);
  if (!r || r->number != revision) return {};
  auto schema = db.get_node(r->node,snap);
  if (!schema) return {};
  auto query = r->relations.resolve(predicate);
  if (type.empty() && (!query || object == subject)) return {};
  if (!type.empty() && (evidence.size() != 1 || object != subject)) return {};

  SemanticProof p;
  p.scope = scope;
  p.revision = revision;
  p.schema_node = r->node;
  p.schema_source = r->source;
  p.snapshot = snap;
  p.as_of = as_of;
  p.type = type;
  p.predicate = predicate;
  p.subject = subject;
  p.object = object;

  struct Step { uint32_t to, edge; std::string rule; };
  std::map<uint32_t,std::vector<Step>> graph;
  std::map<uint32_t,Edge> edges;
  bool transitive = false;
  for (auto id : evidence) {
    auto edge = db.get_edge(id,snap);
    if (!edge || edges.count(id) || edge->origin != EdgeOrigin::Hypothetical ||
        edge->created_version <= schema->created_version) return {};
    auto& m = edge->metadata;
    TemporalValidity window;
    if (m["cognition.schema_node.v1"] != std::to_string(r->node) ||
        m["relation_ontology_contract"] != "strict-v1" || m["source_id"].empty() ||
        !parse_temporal_validity(m,&window) || !valid_at(window,instant)) return {};
    auto a = db.get_node(edge->from,snap), b = db.get_node(edge->to,snap);
    if (!a || !b || !a->metadata["ontology.identity.v1"].starts_with(scope+":") ||
        !b->metadata["ontology.identity.v1"].starts_with(scope+":")) return {};
    auto& from_type = a->metadata["entity_type"];
    auto& to_type = b->metadata["entity_type"];
    auto def = r->relations.definition(m["relation_id"]);
    if (!def || !def->domain_types.count(from_type) || !def->range_types.count(to_type)) return {};
    if (!type.empty()) {
      if (edge->from != subject && edge->to != subject) return {};
      if (!classify(*r,edge->from == subject ? from_type : to_type,p)) return {};
      cite(p,*edge);
      p.path.push_back(subject);
      return p;
    }
    if (def->id != query->canonical_id) return {};
    transitive = def->transitive;
    auto from = edge->from, to = edge->to;
    if (query->swap_endpoints) std::swap(from,to);
    graph[from].push_back({to,id,query->swap_endpoints ? "inverse" : "direct"});
    if (def->symmetric) graph[to].push_back({from,id,"symmetric"});
    edges.emplace(id,std::move(*edge));
  }

  // Only traverse the explicitly supplied subgraph. Reconstruct a minimal witness.
  std::queue<uint32_t> queue;
  queue.push(subject);
  std::map<uint32_t,Step> previous;
  while (!queue.empty() && !previous.count(object)) {
    auto current = queue.front();
    queue.pop();
    for (const auto& step : graph[current]) {
      if (step.to == subject || previous.count(step.to)) continue;
      previous.emplace(step.to,Step{current,step.edge,step.rule});
      if (transitive) queue.push(step.to);
    }
  }
  if (!previous.count(object)) return {};
  for (auto id = object; id != subject; id = previous.at(id).to) p.path.push_back(id);
  p.path.push_back(subject);
  std::reverse(p.path.begin(),p.path.end());
  for (size_t i = 1; i < p.path.size(); ++i) {
    const auto& step = previous.at(p.path[i]);
    cite(p,edges.at(step.edge));
    p.rules.push_back(step.rule);
  }
  if (p.premises.size() > 1) p.rules.push_back("transitive");
  return p;
}

bool dimensions_match(const OntologyRevision& r, const CognitiveSpec& spec) {
  if (spec.scope != r.scope || !r.quantities.count(spec.output)) return false;
  std::array<int,8> sum{};
  for (const auto& factor : spec.factors) {
    auto unit = r.quantities.find(factor);
    if (unit == r.quantities.end()) return false;
    for (size_t i = 0; i < sum.size(); ++i) sum[i] += unit->second[i];
  }
  return sum == r.quantities.at(spec.output);
}
}  // namespace

std::optional<SemanticProof> SemanticDeduction::prove(const GrapheneDB& db,
    const std::string& scope, uint32_t revision, const std::string& as_of,
    const std::vector<uint32_t>& evidence, uint32_t subject, const std::string& predicate,
    uint32_t object, const std::string& type) {
  return derive(db,db.snapshot(),scope,revision,as_of,evidence,subject,predicate,object,type);
}

bool SemanticDeduction::replay(const GrapheneDB& db, const SemanticProof& p, const std::string& now) {
  auto original = derive(db,p.snapshot,p.scope,p.revision,p.as_of,p.premises,
                         p.subject,p.predicate,p.object,p.type);
  if (!original || *original != p) return false;
  auto current = prove(db,p.scope,p.revision,now,p.premises,p.subject,p.predicate,p.object,p.type);
  if (!current) return false;
  current->snapshot = p.snapshot;
  current->as_of = p.as_of;
  return *current == p;
}

std::optional<ProductProof> SemanticDeduction::product(const GrapheneDB& db,
    const std::string& scope, uint32_t revision, const std::string& output,
    const std::vector<CognitiveInputs>& rows) {
  const auto snap = db.snapshot();
  auto r = OntologyRegistry::load(db,scope,snap);
  if (!r || r->number != revision) return {};
  FiberBundleBuilder fibers;
  CognitiveDeduction d;
  if (!fibers.deduce_cognitive_product(db,scope,output,rows,4096,&d) ||
      !d.derived_rule || d.snapshot != snap) return {};
  std::vector<CognitiveRule> rules;
  size_t bad = 0;
  if (!fibers.cognitive_rules(db,snap,4096,&rules,&bad)) return {};
  std::set<uint32_t> required(d.seed_ancestors.begin(),d.seed_ancestors.end());
  required.insert(*d.derived_rule);
  for (const auto& rule : rules)
    if (required.erase(rule.id) && !dimensions_match(*r,rule.spec)) return {};
  if (!required.empty()) return {};
  return ProductProof{revision,r->node,scope,r->source,output,rows,std::move(d)};
}

bool SemanticDeduction::replay(const GrapheneDB& db, const ProductProof& p) {
  auto current = product(db,p.scope,p.revision,p.output,p.rows);
  if (!current || current->schema_node != p.schema_node || current->schema_source != p.schema_source ||
      !p.deduction.derived_rule || p.deduction.snapshot > current->deduction.snapshot) return false;
  auto historical = OntologyRegistry::load(db,p.scope,p.deduction.snapshot);
  return historical && historical->node == p.schema_node &&
      db.get_node(*p.deduction.derived_rule,p.deduction.snapshot) &&
      current->deduction.derived_rule == p.deduction.derived_rule &&
      current->deduction.seed_ancestors == p.deduction.seed_ancestors &&
      current->deduction.values == p.deduction.values;
}
}  // namespace graphene
