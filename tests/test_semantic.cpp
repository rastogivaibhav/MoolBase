#include "graphene/semantic_deduction.hpp"
#include "graphene/model_world.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace graphene;
using D = SemanticDeduction;
using R = OntologyRegistry;
namespace fs = std::filesystem;
static void check(Status s) { if (!s) throw std::runtime_error(s.message); }
static void require(bool ok) { if (!ok) throw std::runtime_error("semantic proof mismatch"); }

int main() {
  auto path = fs::temp_directory_path() /
      ("semantic-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  DBOptions options;
  options.dimension = 8;
  options.fsync_on_commit = true;
  GrapheneDB db;
  check(db.open(path,options));
  const std::string schema =
      "class leaf\nclass mid\nclass thing\nclass other\nsub leaf mid\nsub mid thing\n"
      "relation in thing thing transitive\nrelation near thing thing symmetric\n"
      "relation causes thing thing direct\ninverse causes caused_by";
  check(R::publish(db,"graph",0,"s",schema));
  check(R::publish(db,"other",0,"s",schema));
  const std::string when = "2026-01-01T00:00:00Z";
  const std::string end = "2026-02-01T00:00:00Z";
  const std::vector<std::pair<int,int>> arcs{{0,1},{1,2},{2,0},{2,3},{4,3},{4,5}};
  bool adjacency[6][6]{}, closure[6][6]{};
  for (auto [i,j] : arcs) adjacency[i][j] = closure[i][j] = true;
  for (int k = 0; k < 6; ++k)
    for (int i = 0; i < 6; ++i)
      for (int j = 0; j < 6; ++j)
        closure[i][j] |= closure[i][k] && closure[k][j];

  std::map<std::string,std::vector<uint32_t>> edges;
  std::map<int,uint32_t> ids;
  for (std::string name : {"in","near","causes"}) {
    std::vector<StrictRelationRecord> records;
    for (auto [i,j] : arcs) {
      auto a = std::to_string(i), b = std::to_string(j);
      GenericRelationRecord f{a,name,b,"leaf","leaf","src"+a};
      f.valid_from = when;
      f.valid_until = end;
      records.push_back({f,a,b});
    }
    GenericIngestResult out;
    check(R::ingest(db,"graph",1,records,&out));
    edges[name] = out.inserted_edges;
    for (int i = 0; i < 6; ++i) ids[i] = out.entity_nodes.at(std::to_string(i));
  }
  edges["caused_by"] = edges["causes"];
  auto snap = db.snapshot();
  size_t hits = 0, total = 0;
  for (const auto& [name,evidence] : edges) {
    for (int i = 0; i < 6; ++i) for (int j = 0; j < 6; ++j) {
      if (i == j) continue;
      bool expected = adjacency[i][j];
      if (name == "near") expected |= adjacency[j][i];
      if (name == "caused_by") expected = adjacency[j][i];
      if (name == "in") expected = closure[i][j];
      auto p = D::prove(db,"graph",1,when,evidence,ids[i],name,ids[j]);
      require(p.has_value() == expected);
      ++total;
      if (p) {
        ++hits;
        require(D::replay(db,*p,end));
      }
    }
  }
  require(total == 120);
  std::cout << "matrix agreement " << total << " positives " << hits << '\n';
  auto& in = edges.at("in");
  auto a = ids.at(0), b = ids.at(3);
  auto p = D::prove(db,"graph",1,when,in,a,"in",b).value();
  require(p.premises.size() == 3 && p.rules.back() == "transitive");
  auto c = D::prove(db,"graph",1,when,{in[0]},a,"",a,"thing").value();
  require(c.classes == std::vector<std::string>({"leaf","mid","thing"}) && D::replay(db,c,end));
  require(!D::prove(db,"graph",1,when,{in[0]},a,"",a,"other"));
  require(!D::prove(db,"graph",1,when,std::vector<uint32_t>(257,in[0]),a,"in",b));
  require(!D::prove(db,"graph",1,when,{in[0],in[0]},a,"in",ids[1]));
  require(!D::prove(db,"other",1,when,in,a,"in",b));
  require(!D::prove(db,"graph",1,"2025-12-31T23:59:59Z",in,a,"in",b));
  require(!D::replay(db,p,"2026-02-01T00:00:00.001Z"));
  auto forged = p;
  forged.sources[0] = "wrong";
  require(!D::replay(db,forged,end));
  require(snap == db.snapshot());
  check(db.close());
  check(db.open(path,options));
  require(D::replay(db,p,end));
  check(db.delete_node(ids[1]));
  require(!D::replay(db,p,end) && !D::replay(db,c,end));
  auto live = D::prove(db,"graph",1,when,{in[5]},ids[4],"in",ids[5]).value();
  check(R::publish(db,"graph",1,"next",schema));
  require(!D::replay(db,live,end) && !D::prove(db,"graph",2,end,{in[5]},ids[4],"in",ids[5]));

  ModelWorldScheduler scheduler;
  uint32_t seed = 0;
  check(scheduler.add_cognitive_seed(db,{"calc","p",{"x","x"}},"test",&seed));
  check(scheduler.add_cognitive_seed(db,{"calc","r",{"p","y"}},"test"));
  CognitiveReport report;
  check(scheduler.run_cognitive(db,{},&report));
  const std::string units =
      "unit m 1 0 0 0 0 0 0 0\nunit area 2 0 0 0 0 0 0 0\nunit cm2 2 0 0 0 0 0 0 -4\n"
      "unit scalar 0 0 0 0 0 0 0 0\nquantity x m\nquantity y scalar\nquantity r area\nquantity p ";
  const std::vector<CognitiveInputs> rows{{{"x",-3},{"y",5}}};
  uint32_t v = 0;
  for (std::string unit : {"m","cm2","area"}) {
    check(R::publish(db,"calc",v,"math",units+unit));
    ++v;
    snap = db.snapshot();
    auto answer = D::product(db,"calc",v,"r",rows);
    require(answer.has_value() == (unit == "area") && snap == db.snapshot());
    if (answer) {
      require(answer->deduction.values == std::vector<int64_t>{45} && D::replay(db,*answer));
      check(db.delete_node(seed));
      require(!D::replay(db,*answer));
    }
  }
  check(db.close());
  fs::remove_all(path);
}
