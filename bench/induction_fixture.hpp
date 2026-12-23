#pragma once
#include "graphene/ontology_induction.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace induction_test {
using namespace graphene;
namespace fs = std::filesystem;
inline void require(bool ok) { if (!ok) throw std::runtime_error("induction mismatch"); }
inline void check(Status s) { if (!s) throw std::runtime_error(s.message); }

struct Fixture {
  GrapheneDB db;
  DBOptions opts;
  fs::path path;
  InductionRequest q{{"opaque",1,"2026-01-01T00:00:00Z"},{}};
  std::string schema = "class item";
  std::vector<ConditionalLink> gold;

  Fixture(int seed,int depth,std::string control = "") {
    path = fs::temp_directory_path()/("induction-"+std::to_string(seed)+"-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(fs::create_directory(path));
    opts.dimension = 8;
    opts.fsync_on_commit = true;
    check(db.open(path,opts));
    auto name = [seed](int i) { return "r"+std::to_string((i*7+seed*3)%13); };
    for (int i = 0; i < 11; ++i) schema += "\nrelation "+name(i)+" item item direct";
    check(OntologyRegistry::publish(db,"opaque",0,"fixture",schema));
    std::vector<StrictRelationRecord> rows;
    for (int i = 0; i < 3; ++i) {
      auto id = [i](int j) { return "n"+std::to_string(10*i+j); };
      auto add = [&](int x,int r,int y) {
        GenericRelationRecord row{id(x),name(r),id(y),"item","item","fixture"};
        if (control == "dated" && r == 1) {
          row.valid_from = "2025-01-01T00:00:00Z";
          row.valid_until = "2026-01-01T00:00:00Z";
        }
        rows.push_back({row,id(x),id(y)});
      };
      for (int j = 0; j < depth; ++j) add(j,j,j+1);
      if (control == "tie") add(0,10,1);
      for (int j = 2; j <= depth; ++j) {
        q.targets[name(j+2)] = name(j+5);
        if (i == 2) continue;
        if (i == 0 || control != "missing") add(0,j+2,j);
        add(j,j+5,0);
      }
      if (i == 0 && control == "conflict") add(0,7,2);
      if (i == 0 && control == "outside") add(1,4,0);
    }
    GenericIngestResult out;
    check(OntologyRegistry::ingest(db,"opaque",1,rows,&out));
    for (int j = 2; j <= depth; ++j)
      gold.emplace_back(name(j+2),out.entity_nodes.at("n20"),out.entity_nodes.at("n2"+std::to_string(j)));
  }
  ~Fixture() {
    db.close();
    std::error_code ec;
    fs::remove_all(path,ec);
  }
};
}  // namespace induction_test
