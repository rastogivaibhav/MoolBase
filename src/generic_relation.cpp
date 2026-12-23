#include "graphene/generic_relation.hpp"
#include "graphene/epistemic.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <sstream>

namespace graphene {
namespace {

uint64_t fnv1a(const std::string& text) {
  uint64_t hash = 1469598103934665603ULL;
  for (unsigned char ch : text) {
    hash ^= ch;
    hash *= 1099511628211ULL;
  }
  return hash;
}

std::string trim(std::string value) {
  const auto first = value.find_first_not_of(" \t\r\n\"");
  if (first == std::string::npos) return {};
  const auto last = value.find_last_not_of(" \t\r\n\"");
  return value.substr(first, last - first + 1);
}

std::vector<std::string> split(const std::string& line, char delimiter) {
  std::vector<std::string> values;
  std::stringstream input(line);
  std::string value;
  while (std::getline(input, value, delimiter)) values.push_back(trim(value));
  return values;
}

bool contains_name(const std::vector<std::string>& values, const std::string& name) {
  const std::string normalised = normalise_entity_name(name);
  return std::any_of(values.begin(), values.end(), [&](const std::string& value) {
    return normalise_entity_name(value) == normalised;
  });
}

EdgeRole role_for(const std::string& relation) {
  if (relation == "caused") return EdgeRole::Causal;
  if (relation == "contradicts") return EdgeRole::Contradicts;
  if (relation == "supersedes") return EdgeRole::Supersedes;
  return EdgeRole::Supports;
}

bool identifier(const std::string& s) {
  return !s.empty() && s.size() <= 128 && std::all_of(s.begin(), s.end(), [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
  });
}

}  // namespace

std::vector<float> deterministic_text_vector(const std::string& text,
                                             uint32_t dimension) {
  std::vector<float> output(dimension, 0.0f);
  if (dimension == 0) return output;
  std::stringstream words(normalise_entity_name(text));
  std::string word;
  while (words >> word) {
    const uint64_t hash = fnv1a(word);
    const size_t index = static_cast<size_t>(hash % dimension);
    output[index] += (hash & 1ULL) ? 1.0f : -1.0f;
  }
  double norm = 0.0;
  for (float value : output) norm += static_cast<double>(value) * value;
  if (norm > 0.0) {
    const float scale = static_cast<float>(1.0 / std::sqrt(norm));
    for (float& value : output) value *= scale;
  }
  return output;
}

uint64_t deterministic_text_signature(const std::string& text) {
  const uint64_t hash = fnv1a(normalise_entity_name(text));
  return (1ULL << (hash % 16)) | (1ULL << (16 + ((hash >> 8) % 16)));
}

GenericRelationParseResult parse_generic_relations(const std::string& text,
                                                   const std::string& format,
                                                   const std::string& source_id) {
  GenericRelationParseResult output;
  std::stringstream input(text);
  std::string line;
  size_t line_number = 0;
  while (std::getline(input, line)) {
    ++line_number;
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;
    GenericRelationRecord record;
    record.source_id = source_id;
    bool parsed = false;
    if (format == "tsv" || format == "pipe") {
      const auto values = split(line, format == "tsv" ? '\t' : '|');
      if (values.size() >= 3) {
        record.subject = values[0];
        record.predicate = values[1];
        record.object = values[2];
        if (values.size() > 3) record.subject_type = values[3];
        if (values.size() > 4) record.object_type = values[4];
        parsed = true;
      }
    } else if (format == "rdf") {
      if (!line.empty() && line.back() == '.') line.pop_back();
      std::stringstream row(line);
      if (row >> record.subject >> record.predicate >> record.object) {
        record.subject = trim(record.subject);
        record.predicate = trim(record.predicate);
        record.object = trim(record.object);
        if (!record.subject.empty() && record.subject.front() == '<' && record.subject.back() == '>')
          record.subject = record.subject.substr(1, record.subject.size() - 2);
        if (!record.predicate.empty() && record.predicate.front() == '<' && record.predicate.back() == '>')
          record.predicate = record.predicate.substr(1, record.predicate.size() - 2);
        if (!record.object.empty() && record.object.front() == '<' && record.object.back() == '>')
          record.object = record.object.substr(1, record.object.size() - 2);
        parsed = true;
      }
    } else if (format == "token") {
      std::stringstream row(line);
      std::string token;
      while (row >> token) {
        const auto position = token.find('=');
        if (position == std::string::npos) continue;
        const std::string key = token.substr(0, position);
        const std::string value = trim(token.substr(position + 1));
        if (key == "SUBJ" || key == "S") record.subject = value;
        else if (key == "REL" || key == "P") record.predicate = value;
        else if (key == "OBJ" || key == "O") record.object = value;
      }
      parsed = !record.subject.empty() && !record.predicate.empty() && !record.object.empty();
    }
    if (!parsed) {
      output.errors.push_back("line " + std::to_string(line_number) + ": cannot parse " + format + " relation");
      continue;
    }
    output.records.push_back(std::move(record));
  }
  return output;
}

Status GenericRelationIngestor::ingest(GrapheneDB& db,
                                       const std::vector<GenericRelationRecord>& records,
                                       const RelationOntology& ontology,
                                       const GenericIngestOptions& options,
                                       GenericIngestResult* out) const {
  if (!out) return Status::error(ErrorCode::InvalidInput, "generic ingest result cannot be null");
  if (options.dimension == 0 || db.dimension() != options.dimension) {
    return Status::error(ErrorCode::InvalidInput, "generic ingest dimension must match the open database");
  }
  GenericIngestResult result;
  std::map<uint32_t, std::string> stored_types;
  auto incompatible = [&](uint32_t id, const std::string& claimed,
                          const std::set<std::string>& allowed) {
    if (!stored_types.count(id)) {
      const auto node = db.get_node(id);
      if (!node) return true;
      auto it = node->metadata.find("entity_type");
      stored_types[id] = it == node->metadata.end() ? "" : it->second;
    }
    const auto& stored = stored_types.at(id);
    if (!stored.empty() && !claimed.empty() && stored != claimed) return true;
    return !allowed.empty() && (!allowed.count(claimed) || !allowed.count(stored));
  };
  auto ensure_entity = [&](const std::string& name, const std::string& type) -> std::optional<uint32_t> {
    const std::string key = normalise_entity_name(name);
    const auto existing_local = result.entity_nodes.find(key);
    if (existing_local != result.entity_nodes.end()) return existing_local->second;
    const auto existing = db.metadata_search("entity_key", key);
    if (existing.size() > 1) {
      result.warnings.push_back("AMBIGUOUS_ENTITY:" + name);
      return std::nullopt;
    }
    if (existing.size() == 1) {
      result.entity_nodes[key] = existing.front();
      return existing.front();
    }
    NodeInput node;
    node.content = name;
    node.vector = deterministic_text_vector(name, options.dimension);
    node.signature = deterministic_text_signature(name);
    node.root = contains_name(options.root_entities, name);
    node.symptom = contains_name(options.symptom_entities, name);
    node.metadata["entity_key"] = key;
    node.metadata["entity_type"] = type;
    node.metadata["source"] = "generic-relation-ingestor";
    uint32_t id = 0;
    const Status status = db.put_node(node, &id);
    if (!status) return std::nullopt;
    stored_types[id] = type;
    result.entity_nodes[key] = id;
    result.inserted_nodes.push_back(id);
    return id;
  };

  for (const auto& record : records) {
    const auto resolved = ontology.resolve(record.predicate);
    std::string predicate;
    bool swap_endpoints = false;
    if (!resolved) {
      predicate = normalise_relation_name(record.predicate);
      if (options.reject_unknown_relations) {
        return Status::error(ErrorCode::InvalidInput, "unknown relation: " + record.predicate);
      }
      result.warnings.push_back("UNKNOWN_RELATION_PRESERVED:" + predicate);
    } else {
      predicate = resolved->canonical_id;
      swap_endpoints = resolved->swap_endpoints;
      const auto validation = ontology.validate(
          predicate, swap_endpoints ? record.object_type : record.subject_type,
          swap_endpoints ? record.subject_type : record.object_type);
      result.warnings.insert(result.warnings.end(), validation.warnings.begin(), validation.warnings.end());
      if (!validation.valid && options.reject_unknown_relations) {
        return Status::error(ErrorCode::InvalidInput, "relation type validation failed: " + predicate);
      }
    }
    const auto subject = ensure_entity(record.subject, record.subject_type);
    const auto object = ensure_entity(record.object, record.object_type);
    if (!subject || !object) {
      result.warnings.push_back("RELATION_SKIPPED_AMBIGUOUS_ENTITY:" + record.subject + "->" + record.object);
      continue;
    }
    EdgeInput edge;
    // Preserve the original expression, but store a graph edge whose
    // endpoints follow the canonical predicate direction.
    edge.from = swap_endpoints ? *object : *subject;
    edge.to = swap_endpoints ? *subject : *object;
    // Caller-supplied source_id is NOT proof of observed-world evidence.
    // An explicit legacy compatibility choice preserves historic behaviour.
    const bool legacy_observed =
        options.source_trust == GenericSourceTrustMode::LegacyObservedExplicit;
    edge.origin = legacy_observed ? EdgeOrigin::Observed : EdgeOrigin::Hypothetical;
    edge.role = role_for(predicate);
    edge.confidence = std::clamp(record.confidence, 0.0, 1.0);
    edge.metadata["relation_id"] = predicate;
    edge.metadata["relation_original_predicate"] = record.predicate;
    edge.metadata["relation_direction_swapped"] = swap_endpoints ? "true" : "false";
    edge.metadata["relation_ontology_contract"] = "direction-v1";
    // Preserve the old permissive write and warning policy, but make defects
    // visible to evidence consumers even after a restart.
    if (const auto def = ontology.definition(predicate)) {
      const bool domain = incompatible(edge.from, swap_endpoints ? record.object_type : record.subject_type,
                                       def->domain_types);
      const bool range = incompatible(edge.to, swap_endpoints ? record.subject_type : record.object_type,
                                      def->range_types);
      if (domain || range)
        edge.metadata["ontology.invalid.v1"] = domain && range ? "both" : domain ? "domain" : "range";
    } else {
      edge.metadata["ontology.invalid.v1"] = "unknown";
    }
    edge.metadata["source_id"] =
        record.source_id.empty() ? "generic-input" : record.source_id;
    edge.metadata["source_trust_contract"] = "generic-source-v2";
    edge.metadata["evidence_authority"] =
        legacy_observed ? "legacy_unverified" : "unverified_input";
    edge.metadata["scientific_truth_verified"] = "false";
    edge.metadata["authenticated_source"] = "false";
    if (legacy_observed) {
      result.warnings.push_back(
          "LEGACY_OBSERVED_UNAUTHENTICATED: explicit compatibility mode; "
          "source_id is not proof of empirical authority");
    }
    if (!record.valid_from.empty()) edge.metadata["valid_from"] = record.valid_from;
    if (!record.valid_until.empty()) edge.metadata["valid_until"] = record.valid_until;
    uint32_t edge_id = 0;
    const Status status = db.put_edge(edge, &edge_id);
    if (!status) return status;
    result.inserted_edges.push_back(edge_id);
  }
  *out = std::move(result);
  return Status::ok();
}

Status GenericRelationIngestor::ingest_strict(GrapheneDB& db,
    const std::vector<StrictRelationRecord>& records, const RelationOntology& ontology,
    const StrictRelationOptions& options, GenericIngestResult* out) const {
  return ingest_at(db, records, ontology, options, out, db.snapshot(), std::nullopt);
}

Status GenericRelationIngestor::ingest_at(GrapheneDB& db,
    const std::vector<StrictRelationRecord>& records, const RelationOntology& ontology,
    const StrictRelationOptions& options, GenericIngestResult* out, uint64_t snap,
    std::optional<uint32_t> schema) const {
  auto reject = [](const char* reason) { return Status::error(ErrorCode::InvalidInput, reason); };
  if (!out) return reject("missing result");
  *out = {};
  if (!db.is_open()) return Status::error(ErrorCode::NotOpen, "database is not open");
  if (records.empty() || records.size() > 256 || !identifier(options.entity_namespace) ||
      options.known_types.empty() || options.known_types.size() > 256 ||
      options.root_ids.size() > 512 || options.symptom_ids.size() > 512)
    return reject("invalid namespace, type vocabulary or batch size");
  for (const auto& type : options.known_types)
    if (!identifier(type)) return reject("invalid type identifier");

  const auto dimension = db.dimension();
  BatchInput batch;
  struct Endpoint {
    uint32_t index;
    bool local;
    std::string name, type;
  };
  std::map<std::string, Endpoint> entities;
  std::vector<std::pair<bool,bool>> local;
  auto bind = [&](const std::string& id, const std::string& name,
                  const std::string& type) -> const Endpoint* {
    if (!identifier(id) || !options.known_types.count(type) || name.size() > 1024 ||
        normalise_entity_name(name).empty()) return nullptr;
    auto found = entities.find(id);
    if (found != entities.end())
      return found->second.name == name && found->second.type == type ? &found->second : nullptr;
    const auto key = options.entity_namespace + ":" + id;
    const auto ids = db.metadata_search("ontology.identity.v1", key, snap);
    if (ids.size() > 1) return nullptr;
    Endpoint endpoint{0, ids.empty(), name, type};
    if (ids.empty()) {
      // At most 16 MiB of newly staged vector payload per transaction.
      if (!dimension || dimension > (16 * 1024 * 1024 / sizeof(float)) / (batch.nodes.size()+1))
        return nullptr;
      endpoint.index = static_cast<uint32_t>(batch.nodes.size());
      NodeInput n;
      n.content = name;
      n.vector = deterministic_text_vector(name, dimension);
      n.signature = deterministic_text_signature(name);
      n.root = options.root_ids.count(id) != 0;
      n.symptom = options.symptom_ids.count(id) != 0;
      n.metadata = {{"ontology.identity.v1",key},{"entity_type",type},{"source","strict-relation-v1"}};
      batch.nodes.push_back(std::move(n));
    } else {
      endpoint.index = ids.front();
      const auto n = db.get_node(endpoint.index, snap);
      if (!n || n->content != name) return nullptr;
      const auto& m = n->metadata;
      if (!m.count("ontology.identity.v1") || m.at("ontology.identity.v1") != key ||
          !m.count("entity_type") || m.at("entity_type") != type ||
          !m.count("source") || m.at("source") != "strict-relation-v1") return nullptr;
    }
    return &entities.emplace(id, std::move(endpoint)).first->second;
  };

  for (const auto& row : records) {
    const auto& f = row.fact;
    if (f.predicate.size() > 256 || f.source_id.size() > 1024 || trim(f.source_id).empty() ||
        f.valid_from.size() > 64 || f.valid_until.size() > 64 ||
        f.subject_type.size() > 128 || f.object_type.size() > 128 ||
        !std::isfinite(f.confidence) || f.confidence < 0 || f.confidence > 1)
      return reject("invalid relation fields");
    const auto resolved = ontology.resolve(f.predicate);
    if (!resolved) return reject("unknown relation");
    auto from = bind(row.subject_id, f.subject, f.subject_type);
    auto to = bind(row.object_id, f.object, f.object_type);
    if (!from || !to) return reject("invalid or conflicting entity, unknown type or vector limit");
    if (resolved->swap_endpoints) std::swap(from, to);
    const auto& predicate = resolved->canonical_id;
    if (!ontology.validate(predicate, from->type, to->type).valid)
      return reject("invalid canonical endpoint types");
    EdgeInput e;
    e.from = from->index;
    e.to = to->index;
    e.confidence = f.confidence;
    e.role = role_for(predicate);
    e.origin = EdgeOrigin::Hypothetical;
    e.metadata = {{"relation_id",predicate},{"relation_original_predicate",f.predicate},
                  {"relation_direction_swapped",resolved->swap_endpoints ? "true" : "false"},
                  {"relation_ontology_contract","strict-v1"},{"source_id",f.source_id},
                  {"source_trust_contract","generic-source-v2"},{"evidence_authority","unverified_input"},
                  {"scientific_truth_verified","false"},{"authenticated_source","false"}};
    if (schema) e.metadata["cognition.schema_node.v1"] = std::to_string(*schema);
    if (!f.valid_from.empty()) e.metadata["valid_from"] = f.valid_from;
    if (!f.valid_until.empty()) e.metadata["valid_until"] = f.valid_until;
    TemporalValidity window;
    if (auto status = parse_temporal_validity(e.metadata, &window); !status) return status;
    local.emplace_back(from->local, to->local);
    batch.edges.push_back(std::move(e));
  }
  BatchResult committed;
  auto status = db.put_relation_batch(batch, local, snap, &committed);
  if (!status) return status;
  for (const auto& [id, endpoint] : entities)
    out->entity_nodes.emplace(id, endpoint.local ? committed.node_ids.at(endpoint.index) : endpoint.index);
  out->inserted_nodes = std::move(committed.node_ids);
  out->inserted_edges = std::move(committed.edge_ids);
  return Status::ok();
}

}  // namespace graphene
