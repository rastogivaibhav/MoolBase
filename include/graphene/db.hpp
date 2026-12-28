#pragma once
#include "graphene/types.hpp"
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/cognitive.hpp"
#endif
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <shared_mutex>

namespace graphene {
#ifdef GRAPHENEDB_ENABLE_COGNITION
struct OntologyJob;
struct InductionRequest;
struct InductionBatch;
struct Corroboration;
struct OntologyResult;
struct AdaptiveRequest;
struct ProbeResult;
struct AuditResult;
#endif

// Explicit topology; independent of the selected physical storage backend.
enum class NeighborhoodKind : uint8_t {
  Geometric,       // Occupied same-layer hex cells, regardless of edges.
  Bonded,          // All visible lattice bonds, traversed in either direction.
  DirectedBonded   // All visible outgoing lattice bonds.
};

class GrapheneDB {
public:
  GrapheneDB();
  ~GrapheneDB();
  GrapheneDB(const GrapheneDB&) = delete;
  GrapheneDB& operator=(const GrapheneDB&) = delete;

  Status open(const std::filesystem::path& path, const DBOptions& options);
  Status close();
  bool is_open() const;

#ifdef GRAPHENEDB_ENABLE_COGNITION
  // Opt-in, database-owned worker. Starts once per open session; close joins it.
  Status start_cognition(const CognitiveBackgroundOptions& options = {});
  // Mutually exclusive with product learning. Uses the same stop and status APIs.
  Status start_ontology(const OntologyJob&, uint32_t idle_ms = 100, uint32_t poll_ms = 25);
  Status start_induction(const InductionRequest&, size_t rounds = 8,
                         uint32_t idle_ms = 100, uint32_t poll_ms = 25);
  std::shared_ptr<const InductionBatch> induction_result() const;
  std::shared_ptr<const InductionBatch> reuse_corroborated(
      const InductionRequest&, const Corroboration&) const;
  // One-round, single-entry reuse. null on close or a racing snapshot change.
  // Supply a canonical lookup to require dated evidence. Advance as_of explicitly.
  std::shared_ptr<const InductionBatch> reuse_induction(
      const InductionRequest&, const std::optional<std::string>& lookup = std::nullopt) const;
  std::shared_ptr<const OntologyResult> ontology_result() const;
  Status start_probes(const AdaptiveRequest&, uint32_t idle_ms = 100, uint32_t poll_ms = 25);
  Status start_measurements(const AdaptiveRequest&, uint32_t idle_ms = 100, uint32_t poll_ms = 25);
  Status start_audited_measurements(const AdaptiveRequest&, uint32_t idle_ms = 100, uint32_t poll_ms = 25);
  std::shared_ptr<const AuditResult> audit_result() const;
  std::shared_ptr<const ProbeResult> probe_result() const;
  Status stop_cognition();
  CognitiveBackgroundReport cognition_status() const;
  size_t cognitive_edge_slots() const;
  Status check_cognition_mode() const;
  // One extra ID signals a record budget overflow to the caller.
  std::vector<uint32_t> cognitive_record_ids(const std::string& key, const std::string& value,
                                             uint64_t snapshot, size_t limit = 4096) const;

#endif
  // Returns a valid capability only when observed_provenance is RequireAuthority
  // and key equals DBOptions::authority_key (constant-time comparison).
  TrustedAuthority issue_authority(const std::string& key) const;

  Status put_node(const NodeInput& input, uint32_t* out_id = nullptr);
  Status put_edge(const EdgeInput& input, uint32_t* out_id = nullptr);
  Status put_batch(const BatchInput& input, BatchResult* out = nullptr);
  Status put_extraction(const ExtractionInput& input, ExtractionResult* out = nullptr);
  Status delete_node(uint32_t id);

  uint64_t snapshot() const;
  uint32_t dimension() const;
  // One past the highest ID ever assigned. IDs are never reused and deletes
  // leave gaps, so scan [0, next) and skip empty lookups; counts are no bound.
  uint32_t next_node_id() const;
  uint32_t next_edge_id() const;
  size_t node_count(uint64_t snapshot_version = kInfVersion) const;
  size_t edge_count(uint64_t snapshot_version = kInfVersion) const;

  std::vector<SearchResult> vector_search(const std::vector<float>& query, size_t k, uint64_t snapshot_version = kInfVersion) const;
  // Best k visible nodes accepted by filter. The filter runs under the database
  // read lock, so it must not call back into this database. Node::vector may be
  // empty in the argument.
  std::vector<SearchResult> vector_search_filtered(
      const std::vector<float>& query, size_t k,
      const std::function<bool(const Node&)>& filter,
      uint64_t snapshot_version = kInfVersion) const;
  MemoryBundle causal_search(const std::vector<float>& query, uint64_t query_signature, QueryMode mode = QueryMode::Empirical, uint64_t snapshot_version = kInfVersion) const;
  std::vector<uint32_t> metadata_search(const std::string& key, const std::string& value, uint64_t snapshot_version = kInfVersion) const;
  std::vector<uint32_t> lattice_neighbors(uint32_t node_id, uint32_t max_hops = 1, uint64_t snapshot_version = kInfVersion) const;
  // Sorted distinct reachable nodes, excluding the start, within max_hops.
  // Historical queries use retained MVCC records; compaction may discard them.
  // Legacy lattice_neighbors above intentionally retains its original behavior.
  std::vector<uint32_t> lattice_neighborhood(uint32_t node_id, NeighborhoodKind kind, uint32_t max_hops = 1, uint64_t snapshot_version = kInfVersion) const;
  std::vector<Edge> incoming_edges(uint32_t node_id, uint64_t snapshot_version = kInfVersion) const;
  std::vector<Edge> outgoing_edges(uint32_t node_id, uint64_t snapshot_version = kInfVersion) const;

  std::optional<Node> get_node(uint32_t id, uint64_t snapshot_version = kInfVersion) const;
  std::optional<Edge> get_edge(uint32_t id, uint64_t snapshot_version = kInfVersion) const;

  Status compact();
  Status backup(const std::filesystem::path& destination_dir) const;
  Status inspect(std::string* out) const;
  Status validate(std::string* out_report = nullptr) const;

private:
  friend class GenericRelationIngestor;
  // Entity lookups must still describe the current snapshot when new node
  // offsets become database IDs. Only the relation adapter uses local offsets.
  Status put_relation_batch(BatchInput&, const std::vector<std::pair<bool,bool>>&,
                            uint64_t expected, BatchResult*);
  Status put_batch_locked(const BatchInput&, BatchResult*);
#ifdef GRAPHENEDB_ENABLE_COGNITION
  friend class OntologyMemory;
  friend class OntologyRegistry;
  friend class ModelWorldScheduler;
  Status put_node_at_snapshot(const NodeInput&, std::optional<uint64_t>, uint32_t*);
  enum class ProbeMode { Labels, Measurements, Audit };
  std::shared_ptr<const InductionBatch> reuse_checked(
      const InductionRequest&,const std::optional<std::string>&,const Corroboration*) const;
  Status start_worker(const CognitiveBackgroundOptions&, std::shared_ptr<const OntologyJob>,
                      std::shared_ptr<const AdaptiveRequest> = {}, ProbeMode = ProbeMode::Labels,
                      std::shared_ptr<const InductionRequest> = {}, size_t rounds = 0);
  Status start_probe_worker(const AdaptiveRequest&,uint32_t,uint32_t,ProbeMode);
  void stop_cognition_unlocked(); // lifecycle mutex held
#endif
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace graphene
