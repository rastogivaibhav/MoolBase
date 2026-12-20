#include "graphene/db.hpp"
#include "graphene/lattice_placement.hpp"
#include "graphene/hex_geometry.hpp"
#include <limits>
#include <stdexcept>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>
using namespace graphene;
namespace fs = std::filesystem;
static fs::path tmpdir(const char* name) {
  auto p = fs::temp_directory_path() / (std::string(name) + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::remove_all(p); fs::create_directories(p); return p;
}
static void require(bool value, const char* message) {
  if (!value) throw std::runtime_error(message);
}
static void test_exact_geometry() {
  using namespace graphene::hex_geometry;
  uint64_t compared = 0;
  for (int32_t R = 0; R <= 64; ++R) {
    uint64_t expected = 0;
    for (int32_t q = -R; q <= R; ++q) {
      for (int32_t r = std::max(-R, -q-R); r <= std::min(R, -q+R); ++r) {
        auto actual = axial_ordinal(q, r, static_cast<uint32_t>(R));
        require(actual && *actual == expected++, "ordinal disagrees with row enumeration");
        ++compared;
      }
    }
    require(expected == 1ULL + 3ULL*R*(R+1), "disk count mismatch");
    require(!axial_ordinal(R+1, 0, R), "outside coordinate accepted");
  }
  require(compared == 274625, "unexpected coverage");
  constexpr auto lo = std::numeric_limits<int32_t>::min();
  constexpr auto hi = std::numeric_limits<int32_t>::max();
  require(distance({lo,lo,0},{hi,hi,0}) == 8589934590LL, "distance overflow");
  require(!neighbor({hi,0,0},0), "positive boundary wrap");
  require(!neighbor({lo,0,0},3), "negative boundary wrap");
  require(neighbor({hi,0,0},3) == LatticeCoord{hi-1,0,0}, "valid boundary neighbor");
  require(!axial_ordinal(lo,lo,64), "extreme coordinate accepted");
  auto last = axial_ordinal(1000000,0,1000000);
  require(last && *last == 3000003000000ULL, "large disk ordinal mismatch");
  require(!axial_ordinal(0,0,1000001), "oversized disk accepted");
  std::cout << "exact_hex_ordinal_comparisons=" << compared << '\n';
}
static void test_explicit_neighborhoods(bool dense, bool primary) {
  auto dir = tmpdir("graphenedb_explicit_neighborhood");
  DBOptions opt;
  opt.dimension = 2;
  opt.require_lattice = true;
  opt.physical_lattice_storage = dense;
  opt.physical_lattice_primary = primary;
  opt.physical_lattice_radius = 8;
  GrapheneDB db;
  require(bool(db.open(dir,opt)), "open explicit-neighborhood database");
  auto node = [&](LatticeCoord coord) {
    NodeInput n; n.content = "cell"; n.vector = {1,0}; n.lattice = coord;
    uint32_t id = 0;
    require(bool(db.put_node(n,&id)), "put cell");
    return id;
  };
  auto edge = [&](uint32_t from, uint32_t to, BondType type, LayerCoupling coupling = LayerCoupling::None) {
    EdgeInput e; e.from=from; e.to=to; e.bond_type=type; e.layer_coupling=coupling;
    require(bool(db.put_edge(e)), "put bond");
  };
  const auto a=node({0,0,0}), b=node({1,0,0}), c=node({0,1,0});
  const auto d=node({0,0,1}), e=node({4,0,0}), f=node({-4,0,0});
  edge(b,a,BondType::Sigma);
  edge(a,d,BondType::VanDerWaals,LayerCoupling::VanDerWaals);
  edge(a,e,BondType::Synthetic);
  edge(e,f,BondType::Defect);
  edge(a,c,BondType::None);
  edge(a,d,BondType::VanDerWaals,LayerCoupling::VanDerWaals);
  const auto old=db.snapshot();
  using K=NeighborhoodKind;
  auto expect=[&](uint32_t id, K kind, uint32_t hops, std::vector<uint32_t> expected, uint64_t snap=kInfVersion) {
    std::sort(expected.begin(),expected.end());
    require(db.lattice_neighborhood(id,kind,hops,snap)==expected,"explicit neighborhood mismatch");
  };
  expect(a,K::Geometric,1,{b,c});
  expect(a,K::Geometric,2,{b,c});
  expect(a,K::Bonded,1,{b,d,e});
  expect(a,K::Bonded,2,{b,d,e,f});
  expect(a,K::DirectedBonded,1,{d,e});
  expect(a,K::DirectedBonded,2,{d,e,f});
  expect(b,K::DirectedBonded,1,{a});
  expect(d,K::DirectedBonded,1,{});
  expect(a,K::Bonded,0,{});
  expect(UINT32_MAX,K::Bonded,1,{});
  expect(a,K::Geometric,1,{},old+1);
  require(bool(db.delete_node(b)), "retire cell");
  const auto replacement=node({1,0,0});
  expect(a,K::Geometric,1,{c,replacement});
  expect(a,K::Bonded,1,{d,e});
  expect(a,K::Geometric,1,{b,c},old);
  expect(a,K::Bonded,1,{b,d,e},old);
  expect(b,K::DirectedBonded,1,{a},old);
  expect(b,K::Bonded,1,{});
  require(bool(db.close()),"close explicit database");
  require(bool(db.open(dir,opt)),"reopen explicit database");
  expect(a,K::Geometric,1,{c,replacement});
  expect(a,K::Bonded,2,{d,e,f});
  expect(a,K::DirectedBonded,2,{d,e,f});
  require(bool(db.close()),"close reopened database");
  fs::remove_all(dir);
}
int main() {
  test_explicit_neighborhoods(false,false);
  test_explicit_neighborhoods(true,false);
  test_explicit_neighborhoods(true,true);
  test_exact_geometry();
  auto dir = tmpdir("graphenedb_physical_lattice_primary_test");
  DBOptions opt; opt.dimension = 4; opt.require_lattice = true; opt.physical_lattice_storage = true; opt.physical_lattice_primary = true; opt.physical_lattice_radius = 8; opt.vector_index_kind = VectorIndexKind::KDTree;
  GrapheneDB db; auto st = db.open(dir, opt); assert(st);
  std::vector<uint32_t> ids;
  for (uint32_t i=0;i<37;++i) { NodeInput n; n.content="memory_"+std::to_string(i); n.vector={1.0f,float(i%3),0.0f,0.1f}; n.lattice=hex_spiral_coord(i,0); uint32_t id=0; st=db.put_node(n,&id); assert(st); ids.push_back(id); }
  auto ns = db.lattice_neighbors(0,2); assert(!ns.empty());
  std::string inspect; st=db.inspect(&inspect); assert(st); assert(inspect.find("physical_lattice_primary=true") != std::string::npos);
  db.close();
  assert(fs::exists(dir/"graphene.lattice.bin")); assert(fs::file_size(dir/"graphene.lattice.bin") > 128);
  assert(fs::exists(dir/"graphene.nodeidx")); assert(fs::file_size(dir/"graphene.nodeidx") > 64);
  GrapheneDB reopened; st=reopened.open(dir,opt); assert(st); assert(reopened.node_count()==37); auto ns2=reopened.lattice_neighbors(0,2); assert(ns2.size()==ns.size()); reopened.close();
  std::cout << "physical_lattice_primary_tests_passed=true\n";
}
