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
int main() {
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
