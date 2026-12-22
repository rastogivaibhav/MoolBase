#include "graphene/generic_relation.hpp"
#ifndef PARENT_READER
#include "graphene/ontology_registry.hpp"
#endif
#include <chrono>
#include <cstdlib>
#include <stdexcept>
using namespace graphene;
namespace fs = std::filesystem;
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }
static void require(bool b) { if (!b) throw std::runtime_error("registry invariant"); }

int main(int argc, char** argv) {
  const bool local = argc == 1;
  const auto path = local ? fs::temp_directory_path() /
      ("schema-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
      : fs::path(argv[1]);
  const std::string mode = local ? "test" : argv[2];
  DBOptions options;
  options.dimension = 8;
  options.fsync_on_commit = true;
  GrapheneDB db;
  check(db.open(path,options));
#ifdef PARENT_READER
  if (mode == "legacy") {
    NodeInput n;
    n.content = "parent";
    n.vector.assign(8,1);
    check(db.put_node(n));
  } else {
    require(db.node_count() == 5 && db.edge_count() == 1);
    require(db.get_edge(0)->metadata.at("cognition.schema_node.v1") == "0");
  }
#else
  using R = OntologyRegistry;
  const std::string base = "class device\nclass pump\nclass place\nsub pump device\n"
      "disjoint place device\nrelation in device place direct\ninverse in contains\n"
      "unit m 1 0 0 0 0 0 0 0\nquantity x m\n";
  if (mode == "legacy") {
    require(db.node_count() == 1 && db.get_node(0)->content == "parent");
    require(!R::load(db,"one",db.snapshot()));
    check(R::publish(db,"one",0,"s",base));
  } else {
    if (mode != "read") {
      for (auto bad : {"sub device pump","sub pump unknown","sub pump place","alias in contains",
                       "relation near device place symmetric","unit a 33 0 0 0 0 0 0 0",
                       "quantity y bad","unknown a"})
        require(!R::publish(db,"one",0,"s",base+bad));
      require(db.node_count() == 0);
      check(R::publish(db,"one",0,"s1",base));
      require(!R::publish(db,"one",0,"s",base));
      StrictRelationRecord ok{{"Paris","contains","Pump","place","pump","obs"},"paris","p"};
      auto bad = ok;
      bad.fact.predicate = "in";
      GenericIngestResult result;
      require(!R::ingest(db,"one",1,{ok,bad},&result));
      require(db.node_count() == 1 && !db.edge_count());
      check(R::ingest(db,"one",1,{ok},&result));
      auto edge = db.get_edge(result.inserted_edges.at(0));
      require(edge && edge->from == result.entity_nodes.at("p"));
      EdgeInput forged;
      forged.from = edge->from;
      forged.to = edge->to;
      forged.metadata = edge->metadata;
      require(!db.put_edge(forged));
      BatchInput batch;
      BatchResult out;
      batch.edges.push_back(forged);
      require(!db.put_batch(batch,&out));
      batch.edges.clear();
      batch.delete_node_ids = {0};
      require(!db.delete_node(0) && !db.put_batch(batch,&out));
      check(R::publish(db,"one",1,"s2",base+"alias in inside"));
      require(!R::ingest(db,"one",1,{ok},&result));
      check(R::publish(db,"two",0,"s3",base));
      if (mode == "wal") std::_Exit(0);
      check(db.close());
      check(db.open(path,options));
    }
    auto first = R::load(db,"one",db.get_node(0)->created_version);
    auto current = R::load(db,"one",db.snapshot());
    auto other = R::load(db,"two",db.snapshot());
    require(first && first->number == 1 && first->source == "s1" && !first->relations.resolve("inside"));
    require(current && current->number == 2 && current->source == "s2" &&
            current->relations.canonicalise("inside") == "in" && current->quantities.at("x")[0] == 1);
    require(other && other->number == 1 && other->scope == "two");
    require(db.get_edge(0)->metadata.at("cognition.schema_node.v1") == "0");
  }
#endif
  check(db.close());
  if (local) fs::remove_all(path);
}
