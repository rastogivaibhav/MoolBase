#include "../bench/ontology_cases.hpp"
#include <algorithm>
#include <atomic>
#include <thread>
#include <limits>

using namespace ontology_cases;

static void require(bool ok) {
  if (!ok) throw std::runtime_error("ontology integrity check failed");
}

static bool reaches(const GrapheneDB& db, uint32_t edge, QueryMode mode) {
  DialecticOptions options;
  options.mode = mode;
  options.minimum_confidence = 0.01;
  options.semantic_candidates = 16;
  const auto target = db.get_node(db.get_edge(edge).value().to).value();
  const auto bundles = GrapheneEvidenceExpander(db).expand(target.vector, 0, options);
  for (const auto& root : bundles.roots)
    for (const auto& path : root.paths)
      if (std::find(path.edges.begin(), path.edges.end(), edge) != path.edges.end()) return true;
  return false;
}

int main() {
  require(run([](GrapheneDB& db, const RelationOntology& ontology, const std::string& ns,
                 const std::vector<Row>& rows) {
    std::vector<StrictRelationRecord> input;
    for (const auto& r : rows) input.push_back({r.fact, r.from, r.to});
    GenericIngestResult result;
    StrictRelationOptions options;
    options.entity_namespace = ns;
    options.known_types = {"work","person","event","artifact","organization"};
    return GenericRelationIngestor().ingest_strict(db,input,ontology,options,&result);
  }) == 0);

  auto path = fs::temp_directory_path() /
      ("strict-extra-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(path));
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 16;
  opts.fsync_on_commit = true;
  check(db.open(path, opts));
  auto ontology = RelationOntology::with_core_relations();
  RelationDefinition typed;
  typed.id = "reports_to";
  typed.domain_types = {"person"};
  typed.range_types = {"team"};
  typed.inverse_aliases = {"has_report"};
  require(ontology.register_relation(typed));
  GenericRelationIngestor writer;
  GenericIngestResult out;
  StrictRelationOptions options;
  options.entity_namespace = "team";
  options.known_types = {"person","team"};
  options.root_ids = {"p"};
  options.symptom_ids = {"t"};
  const StrictRelationRecord row{{"Ops","has_report","Pat","team","person","doc"},"t","p"};
  auto put = [&](const auto& rows) {return writer.ingest_strict(db,rows,ontology,options,&out);};
  check(put(std::vector{row}));
  const auto first = out.inserted_edges.at(0);
  const auto original = db.get_edge(first).value();
  require(original.from == out.entity_nodes.at("p") && original.to == out.entity_nodes.at("t"));
  require(reaches(db,first,QueryMode::Theoretical) && !reaches(db,first,QueryMode::Empirical));
  const auto snap = db.snapshot();
  auto reject = [&](StrictRelationRecord invalid) {
    require(!put(std::vector{row,invalid}));
    require(out.inserted_nodes.empty() && out.inserted_edges.empty() && out.entity_nodes.empty());
    require(db.snapshot() == snap);
  };
  auto bad = row;
  bad.fact.object_type = "unknown"; reject(bad);
  bad = row; bad.fact.confidence = std::numeric_limits<double>::quiet_NaN(); reject(bad);
  bad = row; bad.subject_id = "a:b"; reject(bad);
  bad = row; bad.fact.source_id.clear(); reject(bad);
  bad = row; bad.fact.valid_from = "2026-02-01T00:00:00Z";
  bad.fact.valid_until = "2026-01-01T00:00:00Z"; reject(bad);
  bad = row; std::swap(bad.fact.subject_type,bad.fact.object_type);
  bad.subject_id = "x"; bad.object_id = "y"; reject(bad);
  require(!put(std::vector<StrictRelationRecord>(257,row)) && db.snapshot() == snap);

  // A retired ID leaves a hole. Mixed new and existing endpoints must use
  // the allocator's actual next ID, not the visible node count.
  check(db.delete_node(original.to));
  check(put(std::vector{row}));
  require(out.inserted_nodes.size() == 1 && out.entity_nodes.at("t") != original.to);
  const auto replacement = db.get_edge(out.inserted_edges.at(0)).value();
  require(replacement.from == original.from && replacement.to == out.entity_nodes.at("t"));
  require(db.get_edge(first,snap).has_value());

  // Legacy import remains readable, but invalid types cannot support a path.
  GenericIngestOptions legacy;
  legacy.root_entities = {"Paper"};
  legacy.symptom_entities = {"Author"};
  check(writer.ingest(db,{{"Paper","written_by","Author","person","work","doc"}},
                      ontology,legacy,&out));
  const auto invalid = out.inserted_edges.at(0);
  check(db.close());
  check(db.open(path, opts));
  const auto defects = assess_edge_provenance(db.get_edge(invalid).value()).findings;
  require(defects.size() == 2 && defects[0].code == "RELATION_DOMAIN_INVALID" &&
          defects[1].code == "RELATION_RANGE_INVALID");
  require(!reaches(db,invalid,QueryMode::Theoretical));
  // Valid-looking declarations cannot repair mismatched stored endpoint types.
  check(writer.ingest(db,{{"Paper","written_by","Author","work","person","doc2"}},
                      ontology,legacy,&out));
  require(!path_valid(db.get_edge(out.inserted_edges.at(0)).value()));
  require(!reaches(db,out.inserted_edges.at(0),QueryMode::Theoretical));

  // Concurrent identity creation can retry, but cannot fork an entity.
  const auto before = db.node_count();
  const auto edges = db.edge_count();
  options.entity_namespace = "race";
  std::atomic<int> committed{0};
  auto race = [&] {
    GenericIngestResult result;
    for (int i = 0; i < 8; ++i) {
      const auto status = writer.ingest_strict(db,{row},ontology,options,&result);
      if (status) { ++committed; return; }
      if (status.code != ErrorCode::LockBusy) return;
    }
  };
  std::thread a(race), b(race);
  a.join(); b.join();
  require(committed == 2 && db.node_count() == before + 2 && db.edge_count() == edges + 2);
  require(db.metadata_search("ontology.identity.v1","race:p").size() == 1);
  check(db.validate());
  check(db.close());
  fs::remove_all(path);
}
