#pragma once

#include "graphene/db.hpp"
#include "graphene/entity_resolution.hpp"
#include "graphene/relation_ontology.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace graphene {

struct GenericRelationRecord {
  std::string subject;
  std::string predicate;
  std::string object;
  std::string subject_type;
  std::string object_type;
  std::string source_id;
  double confidence{0.85};
  std::string valid_from;
  std::string valid_until;
};

struct GenericRelationParseResult {
  std::vector<GenericRelationRecord> records;
  std::vector<std::string> errors;
};

// New untrusted relations cannot self-authorize empirical Observed edges.
// LegacyObservedExplicit exists for migration/older call sites ONLY.
enum class GenericSourceTrustMode {
  QuarantineUnverified = 0,
  LegacyObservedExplicit = 1
};

struct GenericIngestOptions {
  GenericSourceTrustMode source_trust{GenericSourceTrustMode::QuarantineUnverified};
  uint32_t dimension{16};
  std::vector<std::string> root_entities;
  std::vector<std::string> symptom_entities;
  bool reject_unknown_relations{false};
};

struct GenericIngestResult {
  std::map<std::string, uint32_t> entity_nodes;
  std::vector<uint32_t> inserted_nodes;
  std::vector<uint32_t> inserted_edges;
  std::vector<std::string> warnings;
};

GenericRelationParseResult parse_generic_relations(const std::string& text,
                                                   const std::string& format,
                                                   const std::string& source_id = "generic-input");

struct StrictRelationRecord {
  GenericRelationRecord fact;
  std::string subject_id;
  std::string object_id;
};

struct StrictRelationOptions {
  std::string entity_namespace;
  std::set<std::string> known_types;
  // Optional hints for newly created nodes only, keyed by external ID.
  std::set<std::string> root_ids;
  std::set<std::string> symptom_ids;
};

class GenericRelationIngestor {
  friend class OntologyRegistry;
  Status ingest_at(GrapheneDB&, const std::vector<StrictRelationRecord>&,
                   const RelationOntology&, const StrictRelationOptions&,
                   GenericIngestResult*, uint64_t, std::optional<uint32_t>) const;
 public:
  // One namespace per atomic batch. Result entity_nodes uses external IDs.
  // No name-based fallback, empirical authority or automatic retries.
  Status ingest_strict(GrapheneDB& db,
                       const std::vector<StrictRelationRecord>& records,
                       const RelationOntology& ontology,
                       const StrictRelationOptions& options,
                       GenericIngestResult* out) const;

  Status ingest(GrapheneDB& db,
                const std::vector<GenericRelationRecord>& records,
                const RelationOntology& ontology,
                const GenericIngestOptions& options,
                GenericIngestResult* out) const;
};

std::vector<float> deterministic_text_vector(const std::string& text,
                                             uint32_t dimension);
uint64_t deterministic_text_signature(const std::string& text);

}  // namespace graphene
