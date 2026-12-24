// Cross-revision probe. Compile without STRICT_WRITER against the parent.
#include "graphene/generic_relation.hpp"
#include <cstdlib>
#include <filesystem>
#include <stdexcept>

using namespace graphene;
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }
static void require(bool b) { if (!b) throw std::runtime_error("ontology recovery mismatch"); }

int main(int argc, char** argv) {
  if (argc != 3) throw std::invalid_argument("directory and wal|close|read required");
  const std::string mode = argv[2];
  DBOptions opts;
  opts.dimension = 16;
  opts.fsync_on_commit = true;
  GrapheneDB db;
  check(db.open(argv[1], opts));
  if (mode == "wal" || mode == "close") {
    require(db.node_count() == 0);
    GenericRelationRecord item{"Document","written_by","Lee","work","person","source1"};
    auto ontology = RelationOntology::with_core_relations();
    GenericIngestResult result;
#ifdef STRICT_WRITER
    StrictRelationOptions options;
    options.entity_namespace = "research";
    options.known_types = {"work","person"};
    auto invalid = item;
    invalid.subject_type = "person";
    require(!GenericRelationIngestor().ingest_strict(db,
            {{item,"doc","author"},{invalid,"other","author"}},ontology,options,&result));
    require(!db.node_count() && !db.edge_count());
    check(GenericRelationIngestor().ingest_strict(db, {{item,"doc","author"}},ontology,options,&result));
#else
    check(GenericRelationIngestor().ingest(db,{item},ontology,{},&result));
#endif
    if (mode == "wal") std::_Exit(0);
  } else {
    require(mode == "read" && db.node_count() == 2 && db.edge_count() == 1);
    const Edge edge = db.get_edge(0).value();
    require(edge.origin == EdgeOrigin::Hypothetical &&
            edge.metadata.at("relation_id") == "authored_by" &&
            edge.metadata.at("source_id") == "source1" &&
            db.get_node(edge.from).value().content == "Document" &&
            db.get_node(edge.to).value().content == "Lee");
#ifdef STRICT_WRITER
    require(edge.metadata.at("relation_ontology_contract") == "direction-v1");
#else
    require(edge.metadata.at("relation_ontology_contract") == "strict-v1");
#endif
    check(db.validate());
  }
  check(db.close());
}
