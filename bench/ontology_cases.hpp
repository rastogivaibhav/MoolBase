#pragma once
#include "graphene/generic_relation.hpp"
#include "graphene/fiber_bundle.hpp"
#include "graphene/epistemic.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace ontology_cases {
using namespace graphene;
namespace fs = std::filesystem;

struct Row {
  GenericRelationRecord fact;
  std::string from = "a", to = "b";
};

inline bool path_valid(const Edge& edge) {
  const auto assessment = assess_edge_provenance(edge);
  DialecticPath path;
  path.root_node = edge.from;
  path.anchor_node = edge.to;
  path.edges = {edge.id};
  path.nodes = {edge.from, edge.to};
  path.score = path.query_relevance = path.target_consistency = 1;
  path.evidence = assessment.evidence;
  path.provenance_findings = assessment.findings;
  RootBundle root;
  root.root_node = edge.from;
  root.paths.push_back(path);
  BundleSet set;
  set.roots.push_back(root);
  const auto bundle = FiberBundleBuilder().build(set);
  return bundle.fibers.at(0).paths.at(0).validity.relation_types_valid;
}

inline void check(Status status) {
  if (!status) throw std::runtime_error(status.message);
}

template<class Ingest>
int run(Ingest ingest) {
  const auto ontology = RelationOntology::with_core_relations();
  auto base = fs::temp_directory_path() /
      ("ontology-cases-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(base)) throw std::runtime_error("temporary directory");
  DBOptions options;
  options.dimension = 16;
  options.fsync_on_commit = true;
  int failures = 0;
  auto record = [&](const std::string& name, bool pass) {
    std::cout << name << '\t' << (pass ? "PASS" : "FAIL") << '\n';
    if (!pass) ++failures;
  };
  const Row good{{"Paper","written_by","Pat","work","person","paper-1"}};
  auto test = [&](const std::string& name, auto body) {
    GrapheneDB db;
    auto dir = base / name;
    check(db.open(dir, options));
    auto write = [&](std::vector<Row> rows, std::string ns = "lab") {
      return ingest(db, ontology, ns, rows);
    };
    auto reopen = [&] {
      check(db.close());
      check(db.open(dir, options));
    };
    record(name, body(db, write, reopen));
    check(db.close());
  };
  auto reject = [&](std::string name, std::vector<Row> rows) {
    test(name, [&](auto& db, auto write, auto reopen) {
      const auto snap = db.snapshot();
      const auto status = write(rows);
      const bool clean = db.snapshot() == snap && !db.node_count() && !db.edge_count();
      reopen();
      return !status && clean && !db.node_count() && !db.edge_count();
    });
  };
  test("forward", [&](auto& db, auto write, auto reopen) {
    check(write({good}));
    reopen();
    auto e = db.get_edge(0).value();
    return e.metadata.at("relation_id") == "authored_by" && path_valid(e) &&
           e.origin == EdgeOrigin::Hypothetical && db.get_node(e.from)->content == "Paper";
  });
  test("inverse", [&](auto& db, auto write, auto reopen) {
    check(write({Row{{"Child","caused_by","Cause","event","event","doc"}}}));
    reopen();
    auto e = db.get_edge(0).value();
    return db.get_node(e.from)->content == "Cause" && db.get_node(e.to)->content == "Child" &&
           e.metadata.at("relation_id") == "caused" && path_valid(e);
  });
  test("same_identity", [&](auto& db, auto write, auto reopen) {
    check(write({good})); reopen(); check(write({good}));
    return db.node_count() == 2 && db.edge_count() == 2;
  });
  test("separate_namespaces", [&](auto& db, auto write, auto reopen) {
    check(write({good})); reopen(); check(write({good}, "lab2"));
    return db.node_count() == 4;
  });
  test("homonyms", [&](auto& db, auto write, auto) {
    auto other = good; other.to = "c";
    check(write({good,other}));
    return db.node_count() == 3;
  });
  test("identity_drift", [&](auto& db, auto write, auto reopen) {
    check(write({good})); reopen();
    auto other = good; other.fact.object = "Someone else";
    const auto snap = db.snapshot();
    auto status = write({other});
    return !status && db.snapshot() == snap && db.node_count() == 2 && db.edge_count() == 1;
  });
  auto row = good;
  row.fact.predicate = "invented";
  reject("unknown_relation",{row});
  reject("late_rejection_atomic",{good,row});
  row = good; row.fact.subject_type.clear();
  reject("missing_domain",{row});
  row = good; row.fact.object_type.clear();
  reject("missing_range",{row});
  row = good; row.fact.object_type = "work";
  reject("wrong_range",{row});
  row = good; row.fact.subject_type = "person";
  reject("wrong_domain",{row});
  row = good; row.fact.confidence = 1.5;
  reject("bad_confidence",{row});
  row = good; row.fact.valid_from = "yesterday";
  reject("bad_time",{row});
  row = good; row.from.clear();
  reject("missing_id",{row});
  row = good; row.to = row.from;
  reject("conflicting_identity",{row});
  // Exercise the old permissive API separately, regardless of adapter.
  for (auto defect : {"valid","domain","range","unknown","missing"}) {
    test(std::string("legacy_bridge_") + defect, [&](auto& db, auto, auto reopen) {
      auto r = good.fact;
      const std::string d = defect;
      if (d == "domain") r.subject_type = "artifact";
      if (d == "range") r.object_type = "organization";
      if (d == "unknown") r.predicate = "unregistered";
      if (d == "missing") r.subject_type.clear();
      GenericIngestResult result;
      check(GenericRelationIngestor().ingest(db,{r},ontology,{},&result));
      reopen();
      return path_valid(db.get_edge(result.inserted_edges.at(0)).value()) == (d == "valid");
    });
  }
  fs::remove_all(base);
  return failures;
}
} // namespace ontology_cases
