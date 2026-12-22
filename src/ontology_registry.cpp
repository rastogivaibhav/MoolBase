#include "graphene/ontology_registry.hpp"

#include <algorithm>
#include <charconv>
#include <sstream>

namespace graphene {
namespace {
constexpr auto catalog = "cognition.ontology.v1";
constexpr size_t max_versions = 256;
Status invalid(const char* why) { return Status::error(ErrorCode::InvalidInput, why); }

bool token(const std::string& s) {
  return !s.empty() && s.size() <= 128 &&
      s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")
          == std::string::npos;
}

// Parsing is shared between admission and replay. No local vocabulary defaults.
bool compile_schema(const std::string& text, OntologyRevision& r) {
  if (text.empty() || text.size() > 32768) return false;
  std::map<std::string,RelationDefinition> properties;
  std::map<std::string,std::array<int,8>> units;
  std::set<std::pair<std::string,std::string>> disjoint;
  std::istringstream lines(text);
  size_t count = 0;
  for (std::string line; std::getline(lines,line);) {
    std::istringstream stream(line);
    stream.imbue(std::locale::classic());
    std::vector<std::string> fields;
    for (std::string word; stream >> word;) {
      if (!token(word) || fields.size() >= 10) return false;
      fields.push_back(word);
    }
    if (fields.empty()) continue;
    if (++count > 512 || fields.size() < 2) return false;
    const auto& op = fields[0];
    const auto& id = fields[1];
    if (op == "class" && fields.size() == 2) {
      if (r.parents.size() >= 128 || !r.parents.try_emplace(id).second) return false;
    } else if ((op == "sub" || op == "disjoint") && fields.size() == 3) {
      const auto& other = fields[2];
      if (!r.parents.count(id) || !r.parents.count(other) || id == other) return false;
      if (op == "sub") {
        if (!r.parents[id].insert(other).second) return false;
      } else if (!disjoint.insert(std::minmax(id,other)).second) return false;
    } else if (op == "relation" && fields.size() == 5) {
      if (id != normalise_relation_name(id) || properties.count(id) ||
          !r.parents.count(fields[2]) || !r.parents.count(fields[3])) return false;
      auto& d = properties[id];
      d.id = id;
      d.domain_types.insert(fields[2]);
      d.range_types.insert(fields[3]);
      d.symmetric = fields[4] == "symmetric";
      d.transitive = fields[4] == "transitive";
      if (d.symmetric && fields[2] != fields[3]) return false;
      if (!d.symmetric && !d.transitive && fields[4] != "direct") return false;
    } else if ((op == "alias" || op == "inverse") && fields.size() == 3) {
      if (!properties.count(id) || normalise_relation_name(fields[2]) != fields[2]) return false;
      auto& d = properties[id];
      (op == "alias" ? d.aliases : d.inverse_aliases).push_back(fields[2]);
    } else if (op == "unit" && fields.size() == 10) {
      if (units.count(id)) return false;
      auto& exponents = units[id];
      for (size_t i = 0; i < exponents.size(); ++i) {
        const auto& s = fields[i+2];
        auto end = s.data()+s.size();
        auto result = std::from_chars(s.data(),end,exponents[i]);
        if (result.ec != std::errc{} || result.ptr != end ||
            exponents[i] < -32 || exponents[i] > 32) return false;
      }
    } else if (op == "quantity" && fields.size() == 3) {
      if (!units.count(fields[2]) || !r.quantities.emplace(id,units.at(fields[2])).second)
        return false;
    } else return false;
  }

  // Only resolve a class once all its parents have closed.
  while (r.ancestors.size() < r.parents.size()) {
    auto before = r.ancestors.size();
    for (const auto& [name,parents] : r.parents) {
      if (r.ancestors.count(name) || !std::all_of(parents.begin(),parents.end(),
          [&](const auto& p){ return r.ancestors.count(p); })) continue;
      auto& types = r.ancestors[name];
      types.insert(name);
      for (const auto& parent : parents)
        types.insert(r.ancestors.at(parent).begin(),r.ancestors.at(parent).end());
      for (const auto& [a,b] : disjoint)
        if (types.count(a) && types.count(b)) return false;
    }
    if (before == r.ancestors.size()) return false;
  }
  for (auto& entry : properties) {
    auto& d = entry.second;
    const auto domain = *d.domain_types.begin(), range = *d.range_types.begin();
    for (const auto& [name,types] : r.ancestors) {
      if (types.count(domain)) d.domain_types.insert(name);
      if (types.count(range)) d.range_types.insert(name);
    }
    if (!r.relations.register_relation(d)) return false;
  }
  return !r.parents.empty() || !r.quantities.empty();
}
}  // namespace

std::optional<OntologyRevision> OntologyRegistry::load(const GrapheneDB& db,
    const std::string& scope, uint64_t snap) {
  if (!token(scope) || !db.check_cognition_mode() || snap > db.snapshot()) return {};
  auto ids = db.cognitive_record_ids(catalog,scope,snap,max_versions);
  if (ids.empty() || ids.size() > max_versions) return {};
  OntologyRevision r;
  r.node = *std::max_element(ids.begin(),ids.end());
  r.scope = scope;
  r.number = static_cast<uint32_t>(ids.size());
  auto n = db.get_node(r.node,snap);
  if (!n || n->metadata["revision"] != std::to_string(r.number) ||
      !token(n->metadata["source_id"]) || !compile_schema(n->content,r)) return {};
  r.source = n->metadata.at("source_id");
  return r;
}

Status OntologyRegistry::publish(GrapheneDB& db, const std::string& scope,
    uint32_t predecessor, const std::string& source, const std::string& text) {
  if (auto s = db.check_cognition_mode(); !s) return s;
  const auto snap = db.snapshot();
  OntologyRevision candidate;
  if (!token(scope) || !token(source) || predecessor >= max_versions ||
      !compile_schema(text,candidate)) return invalid("invalid ontology declaration");
  if (predecessor == 0) {
    if (!db.cognitive_record_ids(catalog,scope,snap,1).empty()) return invalid("scope exists");
  } else {
    auto prev = load(db,scope,snap);
    if (!prev || prev->number != predecessor) return invalid("stale schema predecessor");
  }
  NodeInput n;
  n.content = text;
  n.vector = deterministic_text_vector(text,db.dimension());
  n.metadata = {{catalog,scope},{"revision",std::to_string(predecessor+1)},{"source_id",source}};
  uint32_t id;
  return db.put_node_at_snapshot(n,snap,&id);
}

Status OntologyRegistry::ingest(GrapheneDB& db, const std::string& scope, uint32_t expected,
    const std::vector<StrictRelationRecord>& rows, GenericIngestResult* result) {
  if (result) *result = {};
  const auto snap = db.snapshot();
  auto r = load(db,scope,snap);
  if (!r || r->number != expected) return invalid("missing or stale schema");
  StrictRelationOptions options;
  options.entity_namespace = scope;
  for (const auto& entry : r->parents) options.known_types.insert(entry.first);
  return GenericRelationIngestor().ingest_at(db,rows,r->relations,options,result,snap,r->node);
}
}  // namespace graphene
