#include "graphene/db.hpp"
#include "graphene/epistemic.hpp"
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/model_world.hpp"
#include "graphene/ontology_idle.hpp"
#include "induction_session.hpp"
#include "graphene/ontology_probe.hpp"
#include "graphene/ontology_memory.hpp"
#include <condition_variable>
#include <thread>
#include <exception>
#endif
#include "graphene/faiss_index.hpp"
#include "graphene/lattice_placement.hpp"
#include "graphene/hex_geometry.hpp"
#include <limits>
#include "graphene/platform.hpp"
#include "numeric_text.hpp"
#include "graphene/vector_index.hpp"
#include "graphene/kdtree_index.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <mutex>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace graphene {

using numeric_text::classic;

namespace {

uint64_t fnv1a(std::string_view s) {
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ull;
  }
  return h;
}

std::string hex_encode(const std::string& input) {
  static const char* hex = "0123456789abcdef";
  std::string out;
  out.reserve(input.size() * 2);
  for (unsigned char c : input) {
    out.push_back(hex[c >> 4]);
    out.push_back(hex[c & 0x0f]);
  }
  return out;
}

bool hex_decode(const std::string& input, std::string* out) {
  if (input.size() % 2 != 0) return false;
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  out->clear();
  out->reserve(input.size() / 2);
  for (size_t i = 0; i < input.size(); i += 2) {
    int hi = val(input[i]);
    int lo = val(input[i + 1]);
    if (hi < 0 || lo < 0) return false;
    out->push_back(static_cast<char>((hi << 4) | lo));
  }
  return true;
}

std::string serialize_vector(std::span<const float> v) {
  auto os = classic<std::ostringstream>();
  os << std::setprecision(9);
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) os << ',';
    os << v[i];
  }
  return os.str();
}

bool parse_vector(const std::string& s, uint32_t dimension, std::vector<float>* out) {
  out->clear();
  out->reserve(std::min<size_t>(dimension, s.size()));
  const char* cur = s.data();
  const char* end = cur + s.size();
  while (cur != end) {
    float value = 0;
    auto [next, error] = std::from_chars(cur, end, value);
    if (error != std::errc{} || (next != end && *next != ',')) {
      // Legacy stof also accepted leading whitespace, '+' and hex floats.
      // Limit that fallback to this field, including the full-consumption check.
      const auto stop = std::find(cur, end, ',');
      try {
        size_t used = 0;
        value = std::stof(std::string(cur, stop), &used);
        if (used != static_cast<size_t>(stop - cur)) return false;
      } catch (const std::exception&) {
        return false;
      }
      next = stop;
    }
    if (!std::isfinite(value)) return false;
    out->push_back(value);
    cur = next == end ? end : next + 1;
  }
  return true;
}

// Shortest of the two forms that reads back exactly, independent of locale.
std::string serialize_double(double value) {
  std::string text;
  for (int precision : {15, std::numeric_limits<double>::max_digits10}) {
    auto os = classic<std::ostringstream>();
    os << std::setprecision(precision) << value;
    text = os.str();
    double parsed = 0;
    if (numeric_text::parse_double(text, &parsed) && parsed == value) break;
  }
  return text;
}

// Records written before serialize_double() kept six decimals, so a retry with
// the original value must still match its rounded form.
bool matches_stored_number(double stored, double requested) {
  return stored == requested || stored == std::stod(std::to_string(requested));
}

std::string serialize_metadata(const std::map<std::string, std::string>& m) {
  auto os = classic<std::ostringstream>();
  bool first = true;
  for (const auto& kv : m) {
    if (!first) os << ';';
    first = false;
    os << hex_encode(kv.first) << '=' << hex_encode(kv.second);
  }
  return os.str();
}

bool parse_metadata(const std::string& s, std::map<std::string, std::string>* out) {
  out->clear();
  if (s.empty()) return true;
  std::stringstream ss(s);
  std::string item;
  while (std::getline(ss, item, ';')) {
    auto pos = item.find('=');
    if (pos == std::string::npos) return false;
    std::string k, v;
    if (!hex_decode(item.substr(0, pos), &k)) return false;
    if (!hex_decode(item.substr(pos + 1), &v)) return false;
    (*out)[k] = v;
  }
  return true;
}

std::vector<std::string> split_tab(std::string_view s) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (true) {
    size_t pos = s.find('\t', start);
    if (pos == std::string::npos) {
      parts.emplace_back(s.substr(start));
      break;
    }
    parts.emplace_back(s.substr(start, pos - start));
    start = pos + 1;
  }
  return parts;
}

std::string make_frame(const std::string& payload) {
  return std::to_string(payload.size()) + "|" + std::to_string(fnv1a(payload)) + "|" + payload + "\n";
}

// Returned payload borrows the line until the next read. Pending transactions
// retain their own copy. Keep the v1 length and full FNV-1a check unchanged.
bool parse_frame_line(std::string_view line, std::string_view* payload) {
  const char* end = line.data() + line.size();
  uint64_t len = 0, checksum = 0;
  const auto a = std::from_chars(line.data(), end, len);
  if (a.ec != std::errc{} || a.ptr == end || *a.ptr != '|') return false;
  const auto b = std::from_chars(a.ptr + 1, end, checksum);
  if (b.ec != std::errc{} || b.ptr == end || *b.ptr != '|') return false;
  const std::string_view data(b.ptr + 1, static_cast<size_t>(end - (b.ptr + 1)));
  if (data.size() != len || fnv1a(data) != checksum) return false;
  *payload = data;
  return true;
}

bool visible_node(const Node& n, uint64_t snap) {
  return n.created_version <= snap && snap < n.deleted_version;
}

bool visible_edge(const Edge& e, const std::vector<Node>& nodes, uint64_t snap) {
  if (!(e.created_version <= snap && snap < e.deleted_version)) return false;
  if (e.from >= nodes.size() || e.to >= nodes.size()) return false;
  return visible_node(nodes[e.from], snap) && visible_node(nodes[e.to], snap);
}

int popcount64(uint64_t x) { return static_cast<int>(std::popcount(x)); }

bool edge_allowed_for_mode(const Edge& edge, QueryMode mode) {
  if (has_relation_defect(edge)) return false;
  if (mode == QueryMode::Empirical) {
    return (edge.origin == EdgeOrigin::Observed || edge.origin == EdgeOrigin::Discovered) &&
           edge.role != EdgeRole::Analogical;
  }
  if (mode == QueryMode::Balanced) return edge.origin != EdgeOrigin::Hypothetical;
  return true;
}

double cosine(const std::vector<float>& a, std::span<const float> b) {
  if (a.size() != b.size() || a.empty()) return -1.0;
  double dot = 0.0, na = 0.0, nb = 0.0;
  for (size_t i = 0; i < a.size(); ++i) {
    dot += static_cast<double>(a[i]) * b[i];
    na += static_cast<double>(a[i]) * a[i];
    nb += static_cast<double>(b[i]) * b[i];
  }
  if (na == 0.0 || nb == 0.0) return -1.0;
  return dot / (std::sqrt(na) * std::sqrt(nb));
}

std::string bool_s(bool b) { return b ? "1" : "0"; }

bool env_enabled(const char* name) {
  const char* v = std::getenv(name);
  return v && std::string(v) == "1";
}

std::string serialize_lattice(const std::optional<LatticeCoord>& coord) {
  if (!coord) return "none";
  return std::to_string(coord->q) + "," + std::to_string(coord->r) + "," + std::to_string(coord->layer);
}

bool parse_lattice(const std::string& s, std::optional<LatticeCoord>* out) {
  if (s == "none" || s.empty()) {
    *out = std::nullopt;
    return true;
  }
  std::stringstream ss(s);
  std::string q, r, layer;
  if (!std::getline(ss, q, ',')) return false;
  if (!std::getline(ss, r, ',')) return false;
  if (!std::getline(ss, layer, ',')) return false;
  std::string extra;
  if (std::getline(ss, extra, ',')) return false;
  try {
    *out = LatticeCoord{std::stoi(q), std::stoi(r), std::stoi(layer)};
    return true;
  } catch (...) {
    return false;
  }
}

bool are_same_layer_hex_neighbors(const LatticeCoord& a, const LatticeCoord& b) {
  if (a.layer != b.layer) return false;
  return hex_geometry::distance(a, b) == 1;
}

bool are_cross_layer_neighbors(const LatticeCoord& a, const LatticeCoord& b, LayerCoupling coupling) {
  if (a.layer == b.layer) return false;
  if (coupling == LayerCoupling::None || coupling == LayerCoupling::SameLayer) return false;
  const int64_t dq = hex_geometry::abs64(int64_t(b.q) - a.q);
  const int64_t dr = hex_geometry::abs64(int64_t(b.r) - a.r);
  return dq <= 1 && dr <= 1;
}

bool is_lattice_bond(BondType bond) {
  return bond == BondType::Sigma || bond == BondType::Pi || bond == BondType::VanDerWaals ||
         bond == BondType::Defect || bond == BondType::Synthetic;
}

const char* vector_index_kind_name(VectorIndexKind kind) {
  switch (kind) {
    case VectorIndexKind::Auto: return "auto";
    case VectorIndexKind::Flat: return "flat";
    case VectorIndexKind::KDTree: return "kdtree";
    case VectorIndexKind::Faiss: return "faiss";
  }
  return "unknown";
}

} // namespace

// A disabled build must not plant authority records for a later enabled build.
static bool reserved_cognitive_metadata(const auto& metadata) {
  for (const auto& entry : metadata)
    if (entry.first.starts_with("cognition.") || entry.first.starts_with("grant.")) return true;
  return false;
}

struct GrapheneDB::Impl {
  struct LatticeCoordHash {
    size_t operator()(const LatticeCoord& c) const {
      uint64_t h = 1469598103934665603ull;
      auto mix = [&](int32_t v) {
        uint32_t u = static_cast<uint32_t>(v);
        for (int i = 0; i < 4; ++i) {
          h ^= static_cast<unsigned char>((u >> (i * 8)) & 0xff);
          h *= 1099511628211ull;
        }
      };
      mix(c.q);
      mix(c.r);
      mix(c.layer);
      return static_cast<size_t>(h);
    }
  };

  mutable std::shared_mutex mu;
#ifdef GRAPHENEDB_ENABLE_COGNITION
  // Lifecycle serializes start/stop/open/close; never held by the worker.
  std::mutex cognitive_lifecycle;
  mutable std::mutex cognitive_mu;
  std::condition_variable cognitive_cv;
  std::thread cognitive_thread;
  bool cognitive_stop{false};
  CognitiveBackgroundReport cognitive_report;
  std::shared_ptr<const OntologyResult> ontology_result;
  std::shared_ptr<const InductionBatch> induction_result;
  struct ReusableInduction {
    InductionRequest request;
    std::optional<std::string> lookup;
    std::optional<Corroboration> policy;
    std::shared_ptr<const InductionBatch> batch;
  };
  // Protected by mu. Never shared across open sessions or serialized.
  std::shared_ptr<const ReusableInduction> reusable;
  std::shared_ptr<const ProbeResult> probe_result;
  std::shared_ptr<const AuditResult> audit_result;
#endif
  bool open{false};
  std::string maintenance_warning;
  // Set when a failed append could not be removed. The log then ends in bytes
  // nobody acknowledged, so nothing may follow them until it is replaced.
  bool wal_damaged{false};
  fs::path dir, wal_path, data_path, manifest_path, physical_lattice_path, physical_lattice_bin_path, nodeidx_path, lock_path;
  DBOptions opt;
  uint64_t authority_nonce{0};
  platform::FileHandle wal_fd{platform::kInvalidFile};
  uint64_t version{1};
  uint64_t txid{1};
  uint32_t next_node_id{0};
  uint32_t next_edge_id{0};
  // Lower bounds recorded by the manifest. Checkpoints discard deleted rows, so
  // the surviving rows alone would allow their IDs and versions to be reused.
  uint32_t manifest_next_node_id{0};
  uint32_t manifest_next_edge_id{0};
  static constexpr const char* kLockMarker = "os-lock";
  platform::FileHandle lock_handle{platform::kInvalidFile};
  // Endpoints named by replayed WAL edges but absent from graphene.data.
  std::vector<uint32_t> unresolved_endpoints;
  size_t live_node_count{0};
  size_t live_edge_count{0};
  std::unique_ptr<VectorIndex> vector_index;
  std::vector<Node> nodes;
  std::vector<Edge> edges;
  std::unordered_map<uint32_t, std::vector<uint32_t>> in_edges;
  std::unordered_map<uint32_t, std::vector<uint32_t>> out_edges;
  std::unordered_map<uint64_t, std::vector<uint32_t>> planes;
  std::unordered_map<std::string, std::vector<uint32_t>> metadata_index;
  std::unordered_map<std::string, std::vector<uint32_t>> relation_index;
  std::unordered_map<LatticeCoord, uint32_t, LatticeCoordHash> lattice_nodes;
  std::unordered_map<uint32_t, std::vector<uint32_t>> lattice_edges;

  // Dense physical hex-lattice index. Cells are sorted by layer/ring/coord;
  // each cell owns fixed six-neighbour slots so lattice traversal can avoid
  // generic edge-vector lookup when physical_lattice_storage is enabled.
  struct DenseLatticeCell {
    LatticeCoord coord;
    uint32_t node_id{UINT32_MAX};
    std::array<uint32_t, 6> neighbor_nodes{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    std::vector<uint32_t> lattice_edge_ids;
  };
  std::vector<DenseLatticeCell> dense_lattice_cells;
  std::unordered_map<uint32_t, uint32_t> dense_lattice_ordinal_by_node;

  struct PhysicalCellRecord {
    int32_t q{0};
    int32_t r{0};
    int32_t layer{0};
    uint32_t node_id{UINT32_MAX};
    uint32_t neighbor_nodes[6]{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    uint64_t vector_dim{0};
    uint64_t content_bytes{0};
    uint32_t flags{0};
    uint32_t checksum{0};
  };

  struct PhysicalLatticeHeader {
    char magic[8];
    uint32_t version;
    uint32_t radius;
    uint64_t cells_per_layer;
    uint64_t visible_cells;
    uint64_t snapshot;
  };

  static uint32_t fnv32_cell(const PhysicalCellRecord& rec) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(&rec);
    size_t n = sizeof(PhysicalCellRecord) - sizeof(uint32_t);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
  }

  static bool axial_disk_ordinal(int32_t q, int32_t r, uint32_t radius, uint64_t* out) {
    const auto ordinal = hex_geometry::axial_ordinal(q, r, radius);
    if (!ordinal) return false;
    *out = *ordinal;
    return true;
  }

  static uint64_t cells_per_layer(uint32_t radius) {
    return 1ull + 3ull * radius * (static_cast<uint64_t>(radius) + 1ull);
  }

  VectorIndexKind resolve_vector_index_kind() const {
    VectorIndexKind kind = opt.vector_index_kind;
    if (kind == VectorIndexKind::Auto) {
      kind = opt.dimension <= 32 ? VectorIndexKind::KDTree : VectorIndexKind::Flat;
    }
    return kind;
  }

  Status validate_vector_index_support() const {
    VectorIndexKind kind = resolve_vector_index_kind();
    if (kind != VectorIndexKind::Faiss) return Status::ok();
#ifdef GRAPHENEDB_HAS_FAISS
    return Status::ok();
#else
    return Status::error(
      ErrorCode::UnsupportedMode,
      "FAISS vector index requested but GrapheneDB was built without FAISS support");
#endif
  }

  std::unique_ptr<VectorIndex> make_vector_index() const {
    VectorIndexKind kind = resolve_vector_index_kind();
    if (kind == VectorIndexKind::Faiss) {
#ifdef GRAPHENEDB_HAS_FAISS
      return std::make_unique<FaissVectorIndex>(
          opt.dimension, FaissIndexOptions{opt.faiss_m, opt.faiss_ef_construction,
                                           opt.faiss_ef_search, opt.faiss_exact_threshold});
#else
      return std::make_unique<FlatVectorIndex>(opt.dimension);
#endif
    }
    if (kind == VectorIndexKind::KDTree) return std::make_unique<KDTreeVectorIndex>(opt.dimension);
    return std::make_unique<FlatVectorIndex>(opt.dimension);
  }

  void ensure_node_slot(uint32_t id) {
    if (nodes.size() <= id) {
      size_t old = nodes.size();
      nodes.resize(static_cast<size_t>(id) + 1);
      for (size_t i = old; i < nodes.size(); ++i) {
        nodes[i].id = static_cast<uint32_t>(i);
        nodes[i].created_version = kInfVersion;
        nodes[i].deleted_version = kInfVersion;
      }
    }
  }

  void ensure_edge_slot(uint32_t id) {
    if (edges.size() <= id) {
      size_t old = edges.size();
      edges.resize(static_cast<size_t>(id) + 1);
      for (size_t i = old; i < edges.size(); ++i) {
        edges[i].id = static_cast<uint32_t>(i);
        edges[i].created_version = kInfVersion;
        edges[i].deleted_version = kInfVersion;
      }
    }
  }

  void index_node_metadata(const Node& n) {
    for (const auto& kv : n.metadata) {
      metadata_index[kv.first + "\x1f" + kv.second].push_back(n.id);
    }
  }

  // Under mu, live flat and FAISS nodes use the index as their vector owner.
  // Staged, recovered and retired nodes retain their own data. Views never
  // escape the lock or survive changes to the index.
  std::span<const float> vector_of(const Node& n) const {
    if (n.vector.empty() && opt.dimension != 0) {
      if (auto* flat = dynamic_cast<const FlatVectorIndex*>(vector_index.get()))
        return flat->stored_vector(n.id);
#ifdef GRAPHENEDB_HAS_FAISS
      if (auto* graph = dynamic_cast<const FaissVectorIndex*>(vector_index.get()))
        return graph->stored_vector(n.id);
#endif
    }
    return n.vector;
  }

  bool index_owns_vectors() const {
#ifdef GRAPHENEDB_HAS_FAISS
    if (dynamic_cast<const FaissVectorIndex*>(vector_index.get())) return true;
#endif
    return dynamic_cast<const FlatVectorIndex*>(vector_index.get()) != nullptr;
  }

  void index_node_vector(Node& n) {
    if (vector_index && vector_index->add(n.id, n.vector) && index_owns_vectors())
      std::vector<float>().swap(n.vector);
  }

  // The graph cache is derived and never authoritative. Save and load failures
  // only cost a rebuild.
  fs::path vector_cache_path() const { return dir / "graphene.hnsw"; }
  bool vector_cache_restored{false};

  void remove_vector_cache() {
    std::error_code ignored;
    fs::remove(vector_cache_path(), ignored);
    fs::remove(fs::path(vector_cache_path().string() + ".tmp"), ignored);
  }

  void load_vector_cache() {
    vector_cache_restored = false;
#ifdef GRAPHENEDB_HAS_FAISS
    auto* graph = dynamic_cast<FaissVectorIndex*>(vector_index.get());
    if (!graph || !opt.persist_vector_index) return;
    try {
      std::ifstream in(vector_cache_path(), std::ios::binary);
      if (!in) return;
      const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      vector_cache_restored = graph->restore(bytes);
    } catch (const std::exception&) {
    }
#endif
  }

  void save_vector_cache() {
    std::string bytes;
#ifdef GRAPHENEDB_HAS_FAISS
    auto* graph = dynamic_cast<FaissVectorIndex*>(vector_index.get());
    if (graph && opt.persist_vector_index) {
      try {
        bytes = graph->serialize();
      } catch (const std::exception&) {
        bytes.clear();
      }
    }
#endif
    if (bytes.empty()) {
      remove_vector_cache();
      return;
    }
    const fs::path tmp(vector_cache_path().string() + ".tmp");
    {
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      out.flush();
      if (!out) {
        remove_vector_cache();
        return;
      }
    }
    if (!platform::durable_replace(tmp, vector_cache_path())) remove_vector_cache();
  }

  void apply_committed_node(const Node& n, bool index_vector = true) {
    ensure_node_slot(n.id);
    nodes[n.id] = n;
    planes[n.signature].push_back(n.id);
    index_node_metadata(n);
    if (n.lattice) lattice_nodes[*n.lattice] = n.id;
    ++live_node_count;
    if (index_vector) index_node_vector(nodes[n.id]);
    add_dense_lattice_node_unlocked(n, version ? version - 1 : 0);
  }

  void apply_committed_nodes(const std::vector<Node>& batch) {
#ifdef GRAPHENEDB_HAS_FAISS
    if (batch.size() > 1) {
      if (auto* graph = dynamic_cast<FaissVectorIndex*>(vector_index.get())) {
        if (graph->add_batch(batch)) {
          for (const auto& n : batch) {
            apply_committed_node(n, false);
            std::vector<float>().swap(nodes[n.id].vector);
          }
          return;
        }
      }
    }
#endif
    for (const auto& n : batch) apply_committed_node(n);
  }

  void prepare_retirement(uint32_t id) {
    // Allocate the historical copy before committing the delete to the WAL.
    if (nodes[id].vector.empty()) nodes[id].vector.reserve(opt.dimension);
  }

  void apply_committed_delete(uint32_t id, uint64_t deleted_version) {
    std::unordered_set<uint32_t> affected;
    if (auto it = in_edges.find(id); it != in_edges.end())
      affected.insert(it->second.begin(), it->second.end());
    if (auto it = out_edges.find(id); it != out_edges.end())
      affected.insert(it->second.begin(), it->second.end());
    size_t hidden = 0;
    for (uint32_t eid : affected)
      if (eid < edges.size() && visible_edge(edges[eid], nodes, deleted_version - 1)) ++hidden;
    // Historical snapshots must still see the row after swap-removal.
    if (nodes[id].vector.empty()) {
      auto v = vector_of(nodes[id]);
      nodes[id].vector.assign(v.begin(), v.end());
    }
    nodes[id].deleted_version = deleted_version;
    if (nodes[id].lattice) lattice_nodes.erase(*nodes[id].lattice);
    if (live_node_count) --live_node_count;
    live_edge_count = hidden > live_edge_count ? 0 : live_edge_count - hidden;
    if (vector_index) (void)vector_index->remove(id);
  }

  void apply_committed_edge(const Edge& e) {
    ensure_edge_slot(e.id);
    edges[e.id] = e;
    out_edges[e.from].push_back(e.id);
    in_edges[e.to].push_back(e.id);
    const auto relation = e.metadata.find("graphene_relation_key");
    if (relation != e.metadata.end()) {
      relation_index[relation->second].push_back(e.id);
    }
    if (is_lattice_bond(e.bond_type)) {
      lattice_edges[e.from].push_back(e.id);
      lattice_edges[e.to].push_back(e.id);
    }
    ++live_edge_count;
  }

  static int64_t hex_ring_distance(const LatticeCoord& c) {
    return hex_geometry::distance(LatticeCoord{0, 0, c.layer}, c);
  }

  static std::array<std::optional<LatticeCoord>, 6> hex_neighbor_coords(const LatticeCoord& c) {
    std::array<std::optional<LatticeCoord>, 6> result;
    for (size_t i = 0; i < result.size(); ++i) result[i] = hex_geometry::neighbor(c, i);
    return result;
  }

  static int opposite_hex_dir(int i) { return (i + 3) % 6; }

  void add_dense_lattice_node_unlocked(const Node& n, uint64_t snap) {
    if (!opt.physical_lattice_storage || !n.lattice || !visible_node(n, snap)) return;
    if (dense_lattice_ordinal_by_node.find(n.id) != dense_lattice_ordinal_by_node.end()) return;
    DenseLatticeCell cell;
    cell.coord = *n.lattice;
    cell.node_id = n.id;
    auto dirs = hex_neighbor_coords(*n.lattice);
    for (size_t i = 0; i < dirs.size(); ++i) {
      if (!dirs[i]) continue;
      auto it = lattice_nodes.find(*dirs[i]);
      if (it != lattice_nodes.end() && it->second < nodes.size() && visible_node(nodes[it->second], snap)) {
        cell.neighbor_nodes[i] = it->second;
      }
    }
    uint32_t ordinal = static_cast<uint32_t>(dense_lattice_cells.size());
    dense_lattice_cells.push_back(cell);
    dense_lattice_ordinal_by_node[n.id] = ordinal;
    for (size_t i = 0; i < cell.neighbor_nodes.size(); ++i) {
      uint32_t nb = cell.neighbor_nodes[i];
      if (nb == UINT32_MAX) continue;
      auto oit = dense_lattice_ordinal_by_node.find(nb);
      if (oit == dense_lattice_ordinal_by_node.end()) continue;
      dense_lattice_cells[oit->second].neighbor_nodes[opposite_hex_dir(static_cast<int>(i))] = n.id;
    }
  }

  PhysicalLatticeHeader make_physical_header_unlocked(uint64_t visible) const {
    const uint32_t radius = opt.physical_lattice_radius == 0 ? 256 : opt.physical_lattice_radius;
    return PhysicalLatticeHeader{{'G','D','B','H','E','X','1','\0'}, 1u, radius, cells_per_layer(radius), visible, version ? version - 1 : 0};
  }

  Status physical_absolute_ordinal_unlocked(const LatticeCoord& coord, uint64_t* out) const {
    if (coord.layer < 0) {
      return Status::error(ErrorCode::InvalidInput, "physical lattice primary requires a non-negative layer");
    }
    const uint32_t radius = opt.physical_lattice_radius == 0 ? 256 : opt.physical_lattice_radius;
    uint64_t ordinal = 0;
    if (!axial_disk_ordinal(coord.q, coord.r, radius, &ordinal)) {
      return Status::error(ErrorCode::InvalidInput, "lattice coord outside physical lattice radius");
    }
    // Reserve room for the entire record, not just the starting offset.
    const auto max_offset = static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max());
    const auto max_ordinal = (max_offset - sizeof(PhysicalLatticeHeader) - sizeof(PhysicalCellRecord)) / sizeof(PhysicalCellRecord);
    const auto layer = static_cast<uint64_t>(coord.layer);
    const auto per_layer = cells_per_layer(radius);
    if (ordinal > max_ordinal || layer > (max_ordinal - ordinal) / per_layer)
      return Status::error(ErrorCode::InvalidInput, "physical lattice offset exceeds stream range");
    *out = layer * per_layer + ordinal;
    return Status::ok();
  }

  void note_maintenance_failure(const char* phase, const Status& status) {
    if (status) return;
    if (!maintenance_warning.empty()) maintenance_warning += "; ";
    maintenance_warning += std::string(phase) + ": " + status.message;
  }

  Status ensure_physical_lattice_binary_file_unlocked() {
    if (!opt.physical_lattice_primary) return Status::ok();
    std::error_code ec;
    if (fs::exists(physical_lattice_bin_path, ec)) return Status::ok();
    auto out = classic<std::ofstream>(physical_lattice_bin_path, std::ios::binary | std::ios::trunc);
    if (!out) return Status::error(ErrorCode::IoError, "cannot create physical lattice binary");
    auto header = make_physical_header_unlocked(live_node_count);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.flush();
    return out ? Status::ok() : Status::error(ErrorCode::IoError, "failed writing physical lattice binary header");
  }

  Status update_physical_header_unlocked() {
    if (!opt.physical_lattice_primary) return Status::ok();
    auto st = ensure_physical_lattice_binary_file_unlocked();
    if (!st) return st;
    std::fstream io(physical_lattice_bin_path, std::ios::binary | std::ios::in | std::ios::out);
    if (!io) return Status::error(ErrorCode::IoError, "cannot open physical lattice binary header for update");
    auto header = make_physical_header_unlocked(live_node_count);
    io.seekp(0);
    io.write(reinterpret_cast<const char*>(&header), sizeof(header));
    io.flush();
    return io ? Status::ok() : Status::error(ErrorCode::IoError, "failed updating physical lattice binary header");
  }

  Status write_physical_cell_record_unlocked(const DenseLatticeCell& c) {
    if (!opt.physical_lattice_primary) return Status::ok();
    auto st = ensure_physical_lattice_binary_file_unlocked();
    if (!st) return st;
    uint64_t absolute = 0;
    st = physical_absolute_ordinal_unlocked(c.coord, &absolute);
    if (!st) return st;
    PhysicalCellRecord rec;
    rec.q = c.coord.q; rec.r = c.coord.r; rec.layer = c.coord.layer; rec.node_id = c.node_id;
    for (size_t i = 0; i < 6; ++i) rec.neighbor_nodes[i] = c.neighbor_nodes[i];
    if (c.node_id < nodes.size() && visible_node(nodes[c.node_id], version ? version - 1 : 0)) {
      rec.vector_dim = vector_of(nodes[c.node_id]).size();
      rec.content_bytes = nodes[c.node_id].content.size();
    }
    rec.flags = 1u; rec.checksum = 0; rec.checksum = fnv32_cell(rec);
    std::fstream io(physical_lattice_bin_path, std::ios::binary | std::ios::in | std::ios::out);
    if (!io) return Status::error(ErrorCode::IoError, "cannot open physical lattice binary for cell update");
    io.seekp(static_cast<std::streamoff>(sizeof(PhysicalLatticeHeader) + absolute * sizeof(PhysicalCellRecord)));
    io.write(reinterpret_cast<const char*>(&rec), sizeof(rec));
    io.flush();
    if (!io) return Status::error(ErrorCode::IoError, "failed writing physical cell record");
    return Status::ok();
  }

  Status append_nodeidx_unlocked(const DenseLatticeCell& c) {
    if (!opt.physical_lattice_primary) return Status::ok();
    const bool exists = fs::exists(nodeidx_path);
    auto idx = classic<std::ofstream>(nodeidx_path, std::ios::binary | std::ios::app);
    if (!idx) return Status::error(ErrorCode::IoError, "cannot append nodeidx");
    if (!exists) idx << "# node_id\tlayer\tq\tr\tordinal\n";
    uint64_t absolute = 0;
    auto st = physical_absolute_ordinal_unlocked(c.coord, &absolute);
    if (!st) return st;
    idx << c.node_id << '\t' << c.coord.layer << '\t' << c.coord.q << '\t' << c.coord.r << '\t' << absolute << '\n';
    idx.flush();
    return idx ? Status::ok() : Status::error(ErrorCode::IoError, "failed appending nodeidx");
  }

  Status write_incremental_physical_lattice_node_unlocked(const Node& n) {
    if (!opt.physical_lattice_primary || !n.lattice) return Status::ok();
    auto oit = dense_lattice_ordinal_by_node.find(n.id);
    if (oit == dense_lattice_ordinal_by_node.end()) return Status::error(ErrorCode::InvalidInput, "node missing from dense lattice index");
    const auto& cell = dense_lattice_cells[oit->second];
    auto st = write_physical_cell_record_unlocked(cell);
    if (!st) return st;
    for (uint32_t nb : cell.neighbor_nodes) {
      if (nb == UINT32_MAX) continue;
      auto nit = dense_lattice_ordinal_by_node.find(nb);
      if (nit != dense_lattice_ordinal_by_node.end()) {
        st = write_physical_cell_record_unlocked(dense_lattice_cells[nit->second]);
        if (!st) return st;
      }
    }
    st = append_nodeidx_unlocked(cell);
    if (!st) return st;
    return update_physical_header_unlocked();
  }

  void rebuild_dense_lattice_index_unlocked(uint64_t snap) {
    dense_lattice_cells.clear();
    dense_lattice_ordinal_by_node.clear();
    if (!opt.physical_lattice_storage) return;
    dense_lattice_cells.reserve(lattice_nodes.size());
    for (const auto& n : nodes) {
      if (!visible_node(n, snap) || !n.lattice) continue;
      DenseLatticeCell c;
      c.coord = *n.lattice;
      c.node_id = n.id;
      auto dirs = hex_neighbor_coords(*n.lattice);
      for (size_t i = 0; i < dirs.size(); ++i) {
        if (!dirs[i]) continue;
        auto it = lattice_nodes.find(*dirs[i]);
        if (it != lattice_nodes.end() && it->second < nodes.size() && visible_node(nodes[it->second], snap)) {
          c.neighbor_nodes[i] = it->second;
        }
      }
      auto eit = lattice_edges.find(n.id);
      if (eit != lattice_edges.end()) {
        for (uint32_t eid : eit->second) {
          if (eid < edges.size() && visible_edge(edges[eid], nodes, snap)) c.lattice_edge_ids.push_back(eid);
        }
        std::sort(c.lattice_edge_ids.begin(), c.lattice_edge_ids.end());
        c.lattice_edge_ids.erase(std::unique(c.lattice_edge_ids.begin(), c.lattice_edge_ids.end()), c.lattice_edge_ids.end());
      }
      dense_lattice_cells.push_back(std::move(c));
    }
    std::sort(dense_lattice_cells.begin(), dense_lattice_cells.end(), [](const DenseLatticeCell& a, const DenseLatticeCell& b) {
      if (a.coord.layer != b.coord.layer) return a.coord.layer < b.coord.layer;
      const auto ar = hex_ring_distance(a.coord), br = hex_ring_distance(b.coord);
      if (ar != br) return ar < br;
      if (a.coord.q != b.coord.q) return a.coord.q < b.coord.q;
      if (a.coord.r != b.coord.r) return a.coord.r < b.coord.r;
      return a.node_id < b.node_id;
    });
    for (uint32_t i = 0; i < dense_lattice_cells.size(); ++i) dense_lattice_ordinal_by_node[dense_lattice_cells[i].node_id] = i;
  }

  bool dense_lattice_enabled() const {
    return opt.physical_lattice_storage && !dense_lattice_cells.empty();
  }

  Status write_physical_lattice_unlocked() {
    if (!opt.physical_lattice_storage) return Status::ok();
    const uint64_t snap = version ? version - 1 : 0;
    rebuild_dense_lattice_index_unlocked(snap);
    const auto& cells = dense_lattice_cells;
    fs::path tmp = physical_lattice_path.string() + ".tmp";
    auto out = classic<std::ofstream>(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return Status::error(ErrorCode::IoError, "cannot write physical lattice tmp");
    out << make_frame("LATTICE_BEGIN\t1\t" + std::to_string(snap) + "\t" + std::to_string(cells.size()));
    for (const auto& c : cells) {
      auto payload = classic<std::ostringstream>();
      payload << "CELL\t" << c.coord.layer << '\t' << c.coord.q << '\t' << c.coord.r << '\t' << c.node_id;
      for (uint32_t n : c.neighbor_nodes) payload << '\t' << (n == UINT32_MAX ? -1 : static_cast<int64_t>(n));
      payload << '\t';
      for (size_t i = 0; i < c.lattice_edge_ids.size(); ++i) {
        if (i) payload << ',';
        payload << c.lattice_edge_ids[i];
      }
      out << make_frame(payload.str());
    }
    out << make_frame("LATTICE_END\t" + std::to_string(fnv1a(std::to_string(snap) + ":" + std::to_string(cells.size()))));
    out.flush();
    if (!out) return Status::error(ErrorCode::IoError, "failed flushing physical lattice tmp");
    out.close();
    auto replace_status = platform::durable_replace(tmp, physical_lattice_path);
    if (!replace_status) return Status::error(replace_status.code, "physical lattice replace failed: " + replace_status.message);
    if (opt.physical_lattice_primary) {
      auto bst = write_physical_lattice_binary_unlocked(cells);
      if (!bst) return bst;
    }
    return Status::ok();
  }

  Status write_physical_lattice_binary_unlocked(const std::vector<DenseLatticeCell>& cells) {
    const uint32_t radius = opt.physical_lattice_radius == 0 ? 256 : opt.physical_lattice_radius;
    PhysicalLatticeHeader header{{'G','D','B','H','E','X','1','\0'}, 1u, radius, cells_per_layer(radius), static_cast<uint64_t>(cells.size()), version ? version - 1 : 0};

    fs::path tmp = physical_lattice_bin_path.string() + ".tmp";
    auto out = classic<std::ofstream>(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return Status::error(ErrorCode::IoError, "cannot write physical lattice binary tmp");
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));

    std::map<uint64_t, PhysicalCellRecord> records;
    for (const auto& c : cells) {
      uint64_t absolute = 0;
      auto st = physical_absolute_ordinal_unlocked(c.coord, &absolute);
      if (!st) return st;
      PhysicalCellRecord rec;
      rec.q = c.coord.q; rec.r = c.coord.r; rec.layer = c.coord.layer; rec.node_id = c.node_id;
      for (size_t i = 0; i < 6; ++i) rec.neighbor_nodes[i] = c.neighbor_nodes[i];
      if (c.node_id < nodes.size() && visible_node(nodes[c.node_id], version ? version - 1 : 0)) {
        rec.vector_dim = vector_of(nodes[c.node_id]).size();
        rec.content_bytes = nodes[c.node_id].content.size();
      }
      rec.flags = 1u;
      rec.checksum = 0; rec.checksum = fnv32_cell(rec);
      records[absolute] = rec;
    }
    for (const auto& kv : records) {
      const uint64_t offset = sizeof(header) + kv.first * sizeof(PhysicalCellRecord);
      out.seekp(static_cast<std::streamoff>(offset));
      out.write(reinterpret_cast<const char*>(&kv.second), sizeof(PhysicalCellRecord));
    }
    out.flush(); out.close();
    if (!out) return Status::error(ErrorCode::IoError, "failed flushing physical lattice binary tmp");
    auto replace_status = platform::durable_replace(tmp, physical_lattice_bin_path);
    if (!replace_status) return Status::error(replace_status.code, "physical lattice binary replace failed: " + replace_status.message);

    fs::path itmp = nodeidx_path.string() + ".tmp";
    auto idx = classic<std::ofstream>(itmp, std::ios::binary | std::ios::trunc);
    if (!idx) return Status::error(ErrorCode::IoError, "cannot write nodeidx tmp");
    idx << "# node_id\tlayer\tq\tr\tordinal\n";
    for (const auto& c : cells) {
      uint64_t absolute = 0;
      auto st = physical_absolute_ordinal_unlocked(c.coord, &absolute);
      if (!st) return st;
      idx << c.node_id << '\t' << c.coord.layer << '\t' << c.coord.q << '\t' << c.coord.r << '\t' << absolute << '\n';
    }
    idx.flush(); idx.close();
    replace_status = platform::durable_replace(itmp, nodeidx_path);
    if (!replace_status) return Status::error(replace_status.code, "nodeidx replace failed: " + replace_status.message);
    return Status::ok();
  }

  Status checkpoint_unlocked() {
    uint64_t snap = version ? version - 1 : 0;
    // The cache may still hold vectors this checkpoint is about to erase.
    remove_vector_cache();
    fs::path tmp = data_path.string() + ".tmp";
    {
      auto out = classic<std::ofstream>(tmp, std::ios::binary | std::ios::trunc);
      if (!out) return Status::error(ErrorCode::IoError, "cannot write data tmp");
      for (const auto& n : nodes) if (visible_node(n, snap)) out << make_frame(node_payload(n, "DATA_NODE"));
      for (const auto& e : edges) if (visible_edge(e, nodes, snap)) out << make_frame(edge_payload(e, "DATA_EDGE"));
      if (env_enabled("GRAPHENEDB_TEST_FAIL_CHECKPOINT_WRITE")) {
        return Status::error(ErrorCode::IoError, "injected checkpoint write failure");
      }
      out.flush();
      if (!out) return Status::error(ErrorCode::IoError, "failed flushing data tmp");
    }
    if (env_enabled("GRAPHENEDB_TEST_FAIL_CHECKPOINT_RENAME")) {
      return Status::error(ErrorCode::IoError, "injected checkpoint rename failure");
    }
    auto replace_status = platform::durable_replace(tmp, data_path);
    if (!replace_status) return Status::error(replace_status.code, "checkpoint replace failed: " + replace_status.message);
    // The WAL still names deleted IDs. Record the ID bounds before discarding it.
    auto manifest_status = write_manifest();
    if (!manifest_status) return manifest_status;
    close_wal_fd_unlocked();
    auto truncate_status = platform::truncate_and_flush(wal_path);
    if (!truncate_status) {
      (void)open_wal_fd_unlocked();
      return Status::error(truncate_status.code, "cannot durably truncate WAL: " + truncate_status.message);
    }
    wal_damaged = false;
    auto ost = open_wal_fd_unlocked();
    if (!ost) return ost;
    auto lst = write_physical_lattice_unlocked();
    if (!lst) return lst;
    maintenance_warning.clear();
    return Status::ok();
  }

  Status maybe_rotate_wal_unlocked() {
    if (opt.wal_rotate_bytes == 0) return Status::ok();
    std::error_code ec;
    auto sz = fs::exists(wal_path, ec) ? fs::file_size(wal_path, ec) : 0;
    if (ec) return Status::error(ErrorCode::IoError, "cannot stat WAL: " + ec.message());
    if (sz >= opt.wal_rotate_bytes) return checkpoint_unlocked();
    return Status::ok();
  }

  Status open_wal_fd_unlocked() {
    if (wal_fd != platform::kInvalidFile) return Status::ok();
    auto st = platform::open_append(wal_path, &wal_fd);
    if (!st) return Status::error(st.code, "open WAL fd failed: " + st.message);
    return Status::ok();
  }

  void close_wal_fd_unlocked() {
    if (wal_fd != platform::kInvalidFile) { platform::close_file(wal_fd); wal_fd = platform::kInvalidFile; }
  }

  Status rollback_wal_append_unlocked(uint64_t size_before) {
    close_wal_fd_unlocked();
    std::error_code ec;
    if (env_enabled("GRAPHENEDB_TEST_FAIL_WAL_ROLLBACK")) ec = std::make_error_code(std::errc::io_error);
    else fs::resize_file(wal_path, size_before, ec);
    if (ec) {
      wal_damaged = true;
      const auto failure = Status::error(ErrorCode::IoError, "rollback WAL append failed: " + ec.message());
      note_maintenance_failure("writes stopped, checkpoint or reopen", failure);
      return failure;
    }
    return open_wal_fd_unlocked();
  }

  Status append_wal_unlocked(const std::vector<std::string>& payloads) {
    if (env_enabled("GRAPHENEDB_TEST_FAIL_WAL_APPEND")) {
      return Status::error(ErrorCode::IoError, "injected WAL append failure");
    }
    if (wal_damaged) return Status::error(ErrorCode::IoError, "WAL is damaged; checkpoint or reopen before writing");
    auto ost = open_wal_fd_unlocked();
    if (!ost) return ost;
    std::error_code ec;
    uint64_t size_before = fs::exists(wal_path, ec) ? fs::file_size(wal_path, ec) : 0;
    if (ec) return Status::error(ErrorCode::IoError, "cannot stat WAL before append: " + ec.message());
    std::string blob;
    for (const auto& p : payloads) blob += make_frame(p);
    if (env_enabled("GRAPHENEDB_TEST_FAIL_WAL_WRITE")) {
      return Status::error(ErrorCode::IoError, "injected WAL write failure");
    }
    auto wst = platform::write_all(wal_fd, blob.data(), blob.size());
    if (!wst) {
      auto rst = rollback_wal_append_unlocked(size_before);
      if (!rst) return rst;
      return Status::error(wst.code, "write WAL failed: " + wst.message);
    }
    if (opt.fsync_on_commit) {
      if (env_enabled("GRAPHENEDB_TEST_FAIL_WAL_FSYNC")) {
        auto rst = rollback_wal_append_unlocked(size_before);
        if (!rst) return rst;
        return Status::error(ErrorCode::IoError, "injected WAL fsync failure");
      }
      auto fst = platform::flush(wal_fd);
      if (!fst) {
        auto rst = rollback_wal_append_unlocked(size_before);
        if (!rst) return rst;
        return Status::error(fst.code, "fsync WAL failed: " + fst.message);
      }
    }
    return Status::ok();
  }

  Status validate_lattice_node_input(const NodeInput& input) const {
    if (opt.require_lattice && !input.lattice) {
      return Status::error(ErrorCode::InvalidInput, "lattice coordinate required");
    }
    if (input.lattice) {
      auto it = lattice_nodes.find(*input.lattice);
      if (it != lattice_nodes.end()) {
        return Status::error(ErrorCode::InvalidInput, "duplicate lattice coordinate");
      }
      if (opt.physical_lattice_primary) {
        uint64_t ignored = 0;
        auto st = physical_absolute_ordinal_unlocked(*input.lattice, &ignored);
        if (!st) return st;
      }
    }
    return Status::ok();
  }

  Status validate_lattice_edge_input(const EdgeInput& input, uint64_t snap) const {
    if (!std::isfinite(input.bond_strength) || input.bond_strength < 0.0 || input.bond_strength > 1.0) {
      return Status::error(ErrorCode::InvalidInput, "bond_strength must be between 0 and 1");
    }
    if (!is_lattice_bond(input.bond_type)) return Status::ok();
    if (input.from >= nodes.size() || input.to >= nodes.size() || !visible_node(nodes[input.from], snap) || !visible_node(nodes[input.to], snap)) {
      return Status::error(ErrorCode::EdgeInvalid, "lattice edge endpoints must exist and be visible");
    }
    return validate_lattice_bond(input, &nodes[input.from], &nodes[input.to]);
  }

  // The single rule for lattice bonds. Endpoints may be nodes of the same batch.
  static Status validate_lattice_bond(const EdgeInput& input, const Node* from, const Node* to) {
    if (!is_lattice_bond(input.bond_type)) return Status::ok();
    if (!from || !to || !from->lattice || !to->lattice) {
      return Status::error(ErrorCode::EdgeInvalid, "lattice bond requires lattice coordinates on both endpoints");
    }
    if (input.bond_type == BondType::Defect || input.bond_type == BondType::Synthetic) return Status::ok();
    if (input.bond_type == BondType::VanDerWaals) {
      if (!are_cross_layer_neighbors(*from->lattice, *to->lattice, input.layer_coupling)) {
        return Status::error(ErrorCode::EdgeInvalid, "VanDerWaals bond requires valid cross-layer neighbor and coupling");
      }
      return Status::ok();
    }
    if (!are_same_layer_hex_neighbors(*from->lattice, *to->lattice)) {
      return Status::error(ErrorCode::EdgeInvalid, "Sigma/Pi bond requires same-layer hex-neighbor coordinates");
    }
    if (input.layer_coupling != LayerCoupling::None && input.layer_coupling != LayerCoupling::SameLayer) {
      return Status::error(ErrorCode::EdgeInvalid, "same-layer lattice bond cannot use cross-layer coupling");
    }
    return Status::ok();
  }

  void rebuild_indexes() {
    in_edges.clear(); out_edges.clear(); planes.clear(); metadata_index.clear(); relation_index.clear(); lattice_nodes.clear(); lattice_edges.clear();
    vector_index = make_vector_index();
    live_node_count = 0; live_edge_count = 0;
    next_node_id = 0; next_edge_id = manifest_next_edge_id; version = std::max<uint64_t>(version, 1);
    uint64_t current_snap = 0;
    for (const auto& n : nodes) {
      if (n.deleted_version != kInfVersion) current_snap = std::max(current_snap, n.deleted_version);
      if (n.created_version != kInfVersion) current_snap = std::max(current_snap, n.created_version);
    }
    for (const auto& e : edges) {
      if (e.created_version == kInfVersion) continue;
      current_snap = std::max(current_snap, e.created_version);
      if (e.deleted_version != kInfVersion) current_snap = std::max(current_snap, e.deleted_version);
    }
    // Trailing tombstones are still named by the WAL, so reserve their IDs.
    next_node_id = std::max(manifest_next_node_id, static_cast<uint32_t>(nodes.size()));
    version = std::max(version, current_snap + 1);
    for (auto& n : nodes) {
      if (n.created_version == kInfVersion) continue;
      next_node_id = std::max(next_node_id, n.id + 1);
      version = std::max(version, n.created_version + 1);
      if (n.deleted_version != kInfVersion) version = std::max(version, n.deleted_version + 1);
      planes[n.signature].push_back(n.id);
      index_node_metadata(n);
      if (n.lattice && visible_node(n, current_snap)) lattice_nodes[*n.lattice] = n.id;
      if (visible_node(n, current_snap)) {
        ++live_node_count;
        index_node_vector(n);
      }
    }
    for (auto& e : edges) {
      if (e.created_version == kInfVersion) continue;
      next_edge_id = std::max(next_edge_id, e.id + 1);
      version = std::max(version, e.created_version + 1);
      if (e.deleted_version != kInfVersion) version = std::max(version, e.deleted_version + 1);
      out_edges[e.from].push_back(e.id);
      in_edges[e.to].push_back(e.id);
      const auto relation = e.metadata.find("graphene_relation_key");
      if (relation != e.metadata.end()) {
        relation_index[relation->second].push_back(e.id);
      }
      if (visible_edge(e, nodes, current_snap)) {
        ++live_edge_count;
        if (is_lattice_bond(e.bond_type)) {
          lattice_edges[e.from].push_back(e.id);
          lattice_edges[e.to].push_back(e.id);
        }
      }
    }
    rebuild_dense_lattice_index_unlocked(current_snap);
    txid = std::max(txid, version + 1);
  }

  bool vector_valid(const std::vector<float>& v, std::string* reason = nullptr) const {
    if (opt.dimension == 0) {
      if (reason) *reason = "database dimension is zero";
      return false;
    }
    if (v.size() != opt.dimension) {
      if (reason) *reason = "expected dimension " + std::to_string(opt.dimension) + ", got " + std::to_string(v.size());
      return false;
    }
    for (float f : v) {
      if (!std::isfinite(f)) {
        if (reason) *reason = "vector contains NaN or infinity";
        return false;
      }
    }
    return true;
  }

  std::string node_payload(const Node& n, const std::string& op) const {
    return op + "\t" + std::to_string(n.id) + "\t" + std::to_string(n.created_version) + "\t" +
           std::to_string(n.deleted_version) + "\t" + std::to_string(n.signature) + "\t" +
           std::to_string(n.incident) + "\t" + bool_s(n.root) + "\t" + bool_s(n.symptom) + "\t" +
           bool_s(n.impact) + "\t" + hex_encode(n.content) + "\t" + serialize_vector(vector_of(n)) + "\t" +
           serialize_lattice(n.lattice) + "\t" + std::to_string(static_cast<int>(n.defect_type)) + "\t" +
           serialize_metadata(n.metadata);
  }

  std::string edge_payload(const Edge& e, const std::string& op) const {
    return op + "\t" + std::to_string(e.id) + "\t" + std::to_string(e.from) + "\t" +
           std::to_string(e.to) + "\t" + std::to_string(static_cast<int>(e.origin)) + "\t" +
           std::to_string(static_cast<int>(e.role)) + "\t" + serialize_double(e.confidence) + "\t" +
           std::to_string(e.created_version) + "\t" + std::to_string(e.deleted_version) + "\t" +
           std::to_string(static_cast<int>(e.bond_type)) + "\t" +
           std::to_string(static_cast<int>(e.defect_type)) + "\t" +
           std::to_string(static_cast<int>(e.layer_coupling)) + "\t" +
           serialize_double(e.bond_strength) + "\t" +
           serialize_metadata(e.metadata);
  }

  using Pending = std::unordered_map<uint64_t, std::vector<std::string>>;

  Status apply_payload(std::string_view payload, Pending* pending = nullptr) {
    try {
      if (pending) {
        // Inspect just the envelope. Only committed records need field decoding.
        const auto first = payload.find('\t');
        if (first == std::string::npos) return Status::error(ErrorCode::WalCorrupt, "transactional record missing txid");
        const auto second = payload.find('\t', first + 1);
        const auto op = payload.substr(0, first);
        const uint64_t t = std::stoull(std::string(payload.substr(first + 1, second - first - 1)));
        if (op == "BEGIN" || op == "COMMIT") {
          if (second != std::string::npos) return Status::error(ErrorCode::WalCorrupt, "bad transaction boundary");
          if (op == "BEGIN") {
            (*pending)[t].clear();
            return Status::ok();
          }
          auto it = pending->find(t);
          if (it == pending->end()) return Status::error(ErrorCode::TransactionIncomplete, "commit without begin");
          for (const auto& rec : it->second) {
            auto st = apply_payload(rec);
            if (!st) return st;
          }
          pending->erase(it);
          return Status::ok();
        }
        auto it = pending->find(t);
        if (it == pending->end()) return Status::error(ErrorCode::TransactionIncomplete, "record without begin");
        if (second == std::string::npos) return Status::error(ErrorCode::WalCorrupt, "bad transactional record");
        auto& record = it->second.emplace_back();
        record.reserve(first + payload.size() - second);
        record.append(op).append(payload.substr(second));
        return Status::ok();
      }
      auto p = split_tab(payload);
      const auto& op = p.front();
      if (op == "BEGIN" || op == "COMMIT")
        return Status::error(ErrorCode::WalCorrupt, "unexpected transaction boundary");
      if (op == "PUT_NODE" || op == "DATA_NODE") {
        if (p.size() != 12 && p.size() != 14) return Status::error(ErrorCode::DataCorrupt, "bad node record field count");
        Node n;
        n.id = static_cast<uint32_t>(std::stoul(p[1]));
        n.created_version = std::stoull(p[2]);
        n.deleted_version = std::stoull(p[3]);
        n.signature = std::stoull(p[4]);
        n.incident = static_cast<uint32_t>(std::stoul(p[5]));
        n.root = p[6] == "1";
        n.symptom = p[7] == "1";
        n.impact = p[8] == "1";
        if (!hex_decode(p[9], &n.content)) return Status::error(ErrorCode::DataCorrupt, "bad content encoding");
        if (!parse_vector(p[10], opt.dimension, &n.vector)) return Status::error(ErrorCode::DataCorrupt, "bad vector encoding");
        size_t metadata_field = 11;
        if (p.size() == 14) {
          if (!parse_lattice(p[11], &n.lattice)) return Status::error(ErrorCode::DataCorrupt, "bad lattice encoding");
          n.defect_type = static_cast<DefectType>(std::stoi(p[12]));
          metadata_field = 13;
        }
        if (!parse_metadata(p[metadata_field], &n.metadata)) return Status::error(ErrorCode::DataCorrupt, "bad metadata encoding");
        std::string reason;
        if (!vector_valid(n.vector, &reason)) return Status::error(ErrorCode::DimensionMismatch, reason);
        ensure_node_slot(n.id);
        nodes[n.id] = std::move(n);
        return Status::ok();
      }
      if (op == "PUT_EDGE" || op == "DATA_EDGE") {
        if (p.size() != 10 && p.size() != 14) return Status::error(ErrorCode::DataCorrupt, "bad edge record field count");
        Edge e;
        e.id = static_cast<uint32_t>(std::stoul(p[1]));
        e.from = static_cast<uint32_t>(std::stoul(p[2]));
        e.to = static_cast<uint32_t>(std::stoul(p[3]));
        e.origin = static_cast<EdgeOrigin>(std::stoi(p[4]));
        e.role = static_cast<EdgeRole>(std::stoi(p[5]));
        if (!numeric_text::parse_double(std::string(p[6]), &e.confidence)) return Status::error(ErrorCode::DataCorrupt, "bad edge confidence");
        e.created_version = std::stoull(p[7]);
        e.deleted_version = std::stoull(p[8]);
        size_t metadata_field = 9;
        if (p.size() == 14) {
          e.bond_type = static_cast<BondType>(std::stoi(p[9]));
          e.defect_type = static_cast<DefectType>(std::stoi(p[10]));
          e.layer_coupling = static_cast<LayerCoupling>(std::stoi(p[11]));
          if (!numeric_text::parse_double(std::string(p[12]), &e.bond_strength)) return Status::error(ErrorCode::DataCorrupt, "bad edge bond strength");
          metadata_field = 13;
        }
        if (!parse_metadata(p[metadata_field], &e.metadata)) return Status::error(ErrorCode::DataCorrupt, "bad edge metadata");
        for (uint32_t endpoint : {e.from, e.to}) {
          if (endpoint < nodes.size()) continue;
          // A crash between checkpoint replacement and WAL truncation leaves a
          // WAL older than graphene.data. The endpoint is then deleted later in
          // the same WAL; check_replayed_endpoints() verifies that.
          if (op == "DATA_EDGE") return Status::error(ErrorCode::EdgeInvalid, "edge endpoint missing during replay");
          unresolved_endpoints.push_back(endpoint);
          ensure_node_slot(endpoint);
        }
        ensure_edge_slot(e.id);
        edges[e.id] = std::move(e);
        return Status::ok();
      }
      if (op == "DELETE_NODE") {
        if (p.size() != 3) return Status::error(ErrorCode::DataCorrupt, "bad delete node record");
        uint32_t id = static_cast<uint32_t>(std::stoul(p[1]));
        uint64_t v = std::stoull(p[2]);
        if (id >= nodes.size()) {
          // Already applied by a checkpoint whose WAL truncation was interrupted.
          // Keep a tombstone so the ID is not reused while the WAL names it.
          if (!fs::exists(data_path)) return Status::error(ErrorCode::NodeNotFound, "delete missing node during replay");
          ensure_node_slot(id);
        }
        nodes[id].deleted_version = v;
        return Status::ok();
      }
      return Status::error(ErrorCode::DataCorrupt, "unknown op: " + op);
    } catch (const std::exception& e) {
      return Status::error(ErrorCode::DataCorrupt, std::string("parse error: ") + e.what());
    }
  }

  Status check_replayed_endpoints() {
    for (uint32_t id : unresolved_endpoints)
      if (nodes[id].created_version == kInfVersion && nodes[id].deleted_version == kInfVersion)
        return Status::error(ErrorCode::EdgeInvalid, "edge endpoint missing during replay");
    unresolved_endpoints.clear();
    return Status::ok();
  }

  Status load_framed_file(const fs::path& path, bool transactional, bool stop_on_bad_frame) {
    if (!fs::exists(path)) return Status::ok();
    std::ifstream in(path, std::ios::binary);
    if (!in) return Status::error(ErrorCode::IoError, "cannot read " + path.string());
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec) return Status::error(ErrorCode::IoError, "cannot stat " + path.string());
    Pending pending;
    uintmax_t offset = 0, last_valid_offset = 0;
    std::string line;
    while (offset < size) {
      if (!std::getline(in, line) || in.bad())
        return Status::error(ErrorCode::IoError, "cannot read frame from " + path.string());
      const bool terminated = !in.eof();
      offset += line.size() + (terminated ? 1 : 0);
      // Never repair a short read as a torn tail. Count bytes before stripping CR.
      if (offset > size || (!terminated && offset != size))
        return Status::error(ErrorCode::IoError, "unexpected file length for " + path.string());
      // Checkpoint/data files written through a Windows text stream use CRLF;
      // the frame format itself defines the terminator, not a payload byte.
      if (terminated && !line.empty() && line.back() == '\r') line.pop_back();
      if (line.empty()) continue;
      if (stop_on_bad_frame && !terminated) {
        in.close();
        fs::resize_file(path, last_valid_offset, ec);
        if (ec) return Status::error(ErrorCode::IoError, "cannot truncate torn WAL tail: " + ec.message());
        auto flush_status = platform::flush_path(path);
        if (!flush_status) return Status::error(flush_status.code, "cannot flush repaired WAL: " + flush_status.message);
        break;
      }
      std::string_view payload;
      if (!parse_frame_line(line, &payload)) {
        return Status::error(
          transactional ? ErrorCode::WalCorrupt : ErrorCode::DataCorrupt,
          "corrupt complete frame in " + path.string());
      }
      Status st = apply_payload(payload, transactional ? &pending : nullptr);
      if (!st) return st;
      last_valid_offset = offset;
    }
    // Pending transactions are intentionally ignored: no COMMIT means no durability.
    return Status::ok();
  }

  Status write_manifest() const {
    auto os = classic<std::ostringstream>();
    os << "graphenedb_manifest_v" << kManifestFormatVersion << "\n";
    os << "storage_format=" << kStorageFormatVersion << "\n";
    os << "wal_frame_format=" << kWalFrameFormatVersion << "\n";
    os << "lattice_format=" << kLatticeFormatVersion << "\n";
    os << "physical_lattice_storage=" << (opt.physical_lattice_storage ? 1 : 0) << "\n";
    os << "physical_lattice_primary=" << (opt.physical_lattice_primary ? 1 : 0) << "\n";
    os << "physical_lattice_radius=" << opt.physical_lattice_radius << "\n";
    os << "extraction_format=" << kExtractionFormatVersion << "\n";
    os << "dimension=" << opt.dimension << "\n";
    os << "version=" << version << "\n";
    os << "next_node_id=" << next_node_id << "\n";
    os << "next_edge_id=" << next_edge_id << "\n";
    os << "next_txid=" << txid << "\n";
    std::string body = os.str();
    body += "checksum=" + std::to_string(fnv1a(body)) + "\n";
    fs::path tmp = manifest_path.string() + ".tmp";
    auto out = classic<std::ofstream>(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return Status::error(ErrorCode::IoError, "cannot write manifest tmp");
    out << body;
    out.flush();
    if (!out) return Status::error(ErrorCode::IoError, "cannot flush manifest tmp");
    out.close();
    if (env_enabled("GRAPHENEDB_TEST_FAIL_MANIFEST_RENAME")) {
      return Status::error(ErrorCode::IoError, "injected manifest rename failure");
    }
    auto replace_status = platform::durable_replace(tmp, manifest_path);
    if (!replace_status) return Status::error(replace_status.code, "manifest replace failed: " + replace_status.message);
    return replace_status;
  }

  Status read_manifest(uint32_t* dim) {
    if (!fs::exists(manifest_path)) return Status::ok();
    std::ifstream in(manifest_path, std::ios::binary);
    if (!in) return Status::error(ErrorCode::IoError, "cannot read manifest");
    std::string line;
    std::string body;
    std::string checksum_text;
    bool saw_header = false;
    bool saw_dimension = false;
    bool saw_next_txid = false;
    auto parse_u64 = [](const std::string& text, uint64_t* out) {
      size_t pos = 0;
      uint64_t v = std::stoull(text, &pos);
      if (pos != text.size()) throw std::invalid_argument("trailing characters");
      *out = v;
    };
    while (std::getline(in, line)) {
      // Legacy Windows writers hashed the logical LF body before text-mode
      // output expanded LF to CRLF. Strip only a CR followed by a consumed LF.
      if (!in.eof() && !line.empty() && line.back() == '\r') line.pop_back();
      if (line.empty()) continue;
      if (line.rfind("checksum=", 0) == 0) {
        checksum_text = line.substr(9);
        continue;
      }
      body += line + "\n";
      if (!saw_header) {
        if (line != "graphenedb_manifest_v" + std::to_string(kManifestFormatVersion)) {
          return Status::error(ErrorCode::DataCorrupt, "bad manifest header");
        }
        saw_header = true;
        continue;
      }
      try {
        if (line.rfind("storage_format=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(15), &v);
          if (v > kStorageFormatVersion) return Status::error(ErrorCode::UnsupportedMode, "unsupported storage format");
        } else if (line.rfind("wal_frame_format=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(17), &v);
          if (v > kWalFrameFormatVersion) return Status::error(ErrorCode::UnsupportedMode, "unsupported WAL frame format");
        } else if (line.rfind("lattice_format=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(15), &v);
          if (v > kLatticeFormatVersion) return Status::error(ErrorCode::UnsupportedMode, "unsupported lattice format");
        } else if (line.rfind("physical_lattice_storage=", 0) == 0) {
          uint64_t ignored = 0; parse_u64(line.substr(25), &ignored);
        } else if (line.rfind("extraction_format=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(18), &v);
          if (v > kExtractionFormatVersion) return Status::error(ErrorCode::UnsupportedMode, "unsupported extraction format");
        } else if (line.rfind("dimension=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(10), &v);
          if (v > UINT32_MAX) return Status::error(ErrorCode::DataCorrupt, "manifest dimension out of range");
          *dim = static_cast<uint32_t>(v);
          saw_dimension = true;
        } else if (line.rfind("next_txid=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(10), &v);
          txid = std::max<uint64_t>(1, v);
          saw_next_txid = true;
        } else if (line.rfind("version=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(8), &v);
          if (v == kInfVersion) return Status::error(ErrorCode::DataCorrupt, "manifest version out of range");
          version = std::max<uint64_t>(1, v);
        } else if (line.rfind("next_node_id=", 0) == 0 || line.rfind("next_edge_id=", 0) == 0) {
          uint64_t v = 0; parse_u64(line.substr(13), &v);
          if (v > UINT32_MAX) return Status::error(ErrorCode::DataCorrupt, "manifest next ID out of range");
          (line[5] == 'n' ? manifest_next_node_id : manifest_next_edge_id) = static_cast<uint32_t>(v);
        }
      } catch (const std::exception& e) {
        return Status::error(ErrorCode::DataCorrupt, std::string("bad manifest numeric field: ") + e.what());
      }
    }
    if (!saw_header) return Status::error(ErrorCode::DataCorrupt, "missing manifest header");
    if (checksum_text.empty()) return Status::error(ErrorCode::DataCorrupt, "missing manifest checksum");
    try {
      uint64_t expected = 0;
      parse_u64(checksum_text, &expected);
      if (expected != fnv1a(body)) return Status::error(ErrorCode::DataCorrupt, "manifest checksum mismatch");
    } catch (const std::exception& e) {
      return Status::error(ErrorCode::DataCorrupt, std::string("bad manifest checksum: ") + e.what());
    }
    if (!saw_dimension) return Status::error(ErrorCode::DataCorrupt, "missing manifest dimension");
    if (!saw_next_txid) return Status::error(ErrorCode::DataCorrupt, "missing manifest next_txid");
    return Status::ok();
  }

  Status acquire_lock() {
    platform::FileHandle handle = platform::kInvalidFile;
    std::string previous;
    auto st = platform::lock_file(lock_path, &handle, &previous);
    if (!st && st.code != ErrorCode::LockBusy) return st;
    // The OS lock is the authority. Leftover contents without kLockMarker come
    // from a version that held no OS lock, so its owner's PID still counts.
    if (!st || (!previous.empty() && !leftover_lock_is_stale(previous))) {
      platform::close_file(handle);
      return Status::error(ErrorCode::LockBusy, "database lock exists: " + lock_path.string());
    }
    st = platform::rewrite_locked_file(handle, std::to_string(platform::current_pid()) + "\n" + kLockMarker + "\n");
    if (!st) {
      platform::remove_locked_file(lock_path, handle);
      return st;
    }
    lock_handle = handle;
    return Status::ok();
  }

  // Call only while holding the OS lock.
  bool leftover_lock_is_stale(const std::string& contents) const {
    if (!opt.recover_stale_lock) return false;
    auto in = classic<std::istringstream>(contents);
    uint64_t pid = 0;
    std::string marker;
    in >> pid >> marker;
    if (marker == kLockMarker) return true;
    if (pid == platform::current_pid()) {
      std::error_code ec;
      const auto started_at = platform::current_process_start_time();
      const auto lock_mtime = fs::last_write_time(lock_path, ec);
      if (!ec && started_at.has_value()) {
        const auto lock_sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
            lock_mtime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
        if (lock_sys < *started_at) return true;
      }
    }
    return pid > 1 && !platform::process_is_alive(pid);
  }

  void release_lock() {
    if (lock_handle == platform::kInvalidFile) return;
    platform::remove_locked_file(lock_path, lock_handle);
    lock_handle = platform::kInvalidFile;
  }

  Path reverse_root(uint32_t anchor, QueryMode mode, uint64_t snap) const {
    Path path;
    if (anchor >= nodes.size() || !visible_node(nodes[anchor], snap)) return path;
    std::vector<uint32_t> queue{anchor};
    std::unordered_map<uint32_t, uint32_t> parent_node;
    std::unordered_map<uint32_t, uint32_t> parent_edge;
    std::unordered_set<uint32_t> seen{anchor};
    uint32_t root = UINT32_MAX;
    for (size_t i = 0; i < queue.size() && i < opt.tuning.max_reverse_bfs_visits; ++i) {
      uint32_t cur = queue[i];
      if (nodes[cur].root) { root = cur; break; }
      auto it = in_edges.find(cur);
      if (it == in_edges.end()) continue;
      for (uint32_t eid : it->second) {
        if (eid >= edges.size() || !visible_edge(edges[eid], nodes, snap)) continue;
        const auto& e = edges[eid];
        if (!edge_allowed_for_mode(e, mode)) continue;
        if (!seen.count(e.from)) {
          seen.insert(e.from);
          parent_node[e.from] = cur;
          parent_edge[e.from] = eid;
          queue.push_back(e.from);
        }
      }
    }
    if (root == UINT32_MAX) return path;
    uint32_t cur = root;
    path.nodes.push_back(cur);
    while (cur != anchor) {
      uint32_t eid = parent_edge.at(cur);
      path.edges.push_back(eid);
      const auto& e = edges[eid];
      path.contains_hypothetical |= (e.origin == EdgeOrigin::Hypothetical);
      path.contains_contradiction |= (e.role == EdgeRole::Contradicts);
      path.score *= std::max(0.0, std::min(1.0, e.confidence));
      cur = parent_node.at(cur);
      path.nodes.push_back(cur);
    }
    return path;
  }

  std::unordered_map<uint32_t, double> propagate_lattice_activation(const std::vector<SearchResult>& anchors, size_t inspect, QueryMode mode, uint64_t snap) const {
    std::unordered_map<uint32_t, double> activation;
    if (!opt.tuning.enable_lattice_retrieval || opt.tuning.lattice_max_hops == 0) return activation;
    struct State { uint32_t node; uint32_t depth; double score; };
    std::vector<State> queue;
    for (size_t i = 0; i < inspect && i < anchors.size(); ++i) {
      if (anchors[i].node_id >= nodes.size() || !visible_node(nodes[anchors[i].node_id], snap)) continue;
      activation[anchors[i].node_id] = std::max(activation[anchors[i].node_id], anchors[i].score);
      queue.push_back({anchors[i].node_id, 0, anchors[i].score});
    }
    for (size_t qi = 0; qi < queue.size(); ++qi) {
      const auto cur = queue[qi];
      if (cur.depth >= opt.tuning.lattice_max_hops) continue;
      if (dense_lattice_enabled()) {
        auto ord_it = dense_lattice_ordinal_by_node.find(cur.node);
        if (ord_it == dense_lattice_ordinal_by_node.end()) continue;
        const auto& cell = dense_lattice_cells[ord_it->second];
        for (uint32_t next : cell.neighbor_nodes) {
          if (next == UINT32_MAX || next >= nodes.size() || !visible_node(nodes[next], snap)) continue;
          double best_strength = 0.85; // Physical adjacency path when no explicit bond exists.
          bool blocked_by_mode = false;
          for (uint32_t eid : cell.lattice_edge_ids) {
            if (eid >= edges.size() || !visible_edge(edges[eid], nodes, snap)) continue;
            const auto& e = edges[eid];
            if (!((e.from == cur.node && e.to == next) || (e.to == cur.node && e.from == next))) continue;
            if (!edge_allowed_for_mode(e, mode)) { blocked_by_mode = true; continue; }
            best_strength = std::max(best_strength, e.bond_strength);
          }
          if (blocked_by_mode && best_strength <= 0.85) continue;
          double score = cur.score * opt.tuning.lattice_decay * best_strength;
          if (nodes[cur.node].lattice && nodes[next].lattice && nodes[cur.node].lattice->layer != nodes[next].lattice->layer) score *= opt.tuning.lattice_cross_layer_penalty;
          if (score <= 0.0) continue;
          auto prev = activation.find(next);
          if (prev == activation.end() || score > prev->second) {
            activation[next] = score;
            queue.push_back({next, cur.depth + 1, score});
          }
        }
        continue;
      }
      auto it = lattice_edges.find(cur.node);
      if (it == lattice_edges.end()) continue;
      for (uint32_t eid : it->second) {
        if (eid >= edges.size() || !visible_edge(edges[eid], nodes, snap)) continue;
        const auto& e = edges[eid];
        if (!edge_allowed_for_mode(e, mode)) continue;
        uint32_t next = e.from == cur.node ? e.to : e.from;
        double penalty = 1.0;
        if (e.bond_type == BondType::Defect || e.defect_type != DefectType::None) penalty *= opt.tuning.lattice_defect_penalty;
        if (nodes[e.from].lattice && nodes[e.to].lattice && nodes[e.from].lattice->layer != nodes[e.to].lattice->layer) penalty *= opt.tuning.lattice_cross_layer_penalty;
        double score = cur.score * opt.tuning.lattice_decay * e.bond_strength * penalty;
        if (score <= 0.0) continue;
        auto prev = activation.find(next);
        if (prev == activation.end() || score > prev->second) {
          activation[next] = score;
          queue.push_back({next, cur.depth + 1, score});
        }
      }
    }
    return activation;
  }
};

GrapheneDB::GrapheneDB() : impl_(new Impl()) {}
GrapheneDB::~GrapheneDB() { close(); }

Status GrapheneDB::open(const fs::path& path, const DBOptions& options) {
#ifdef GRAPHENEDB_ENABLE_COGNITION
  std::lock_guard lifecycle(impl_->cognitive_lifecycle);
#endif
  std::unique_lock lock(impl_->mu);
  if (impl_->open) return Status::ok();
  if (options.dimension == 0) return Status::error(ErrorCode::InvalidOption, "dimension must be greater than zero");
  if (options.physical_lattice_primary && options.physical_lattice_radius > hex_geometry::max_physical_radius)
    return Status::error(ErrorCode::InvalidOption, "physical lattice radius exceeds supported bound");
  impl_->dir = path;
  impl_->wal_path = path / "graphene.wal";
  impl_->data_path = path / "graphene.data";
  impl_->manifest_path = path / "MANIFEST";
  impl_->physical_lattice_path = path / "graphene.lattice";
  impl_->physical_lattice_bin_path = path / "graphene.lattice.bin";
  impl_->nodeidx_path = path / "graphene.nodeidx";
  impl_->lock_path = path / "LOCK";
  impl_->opt = options;
  {
    std::random_device entropy;
    uint64_t nonce = 0;
    while (nonce == 0) nonce = (static_cast<uint64_t>(entropy()) << 32) ^ entropy();
    impl_->authority_nonce = nonce;
  }
  if (impl_->resolve_vector_index_kind() == VectorIndexKind::Faiss &&
      (options.faiss_m < 4 || options.faiss_m > 128 || options.faiss_ef_construction < 1 ||
       options.faiss_ef_search < 1))
    return Status::error(ErrorCode::InvalidOption, "FAISS HNSW settings out of range");
  auto vst = impl_->validate_vector_index_support();
  if (!vst) return vst;
  std::error_code ec;
  const bool directory_exists = fs::exists(path, ec);
  if (ec) return Status::error(ErrorCode::IoError, "cannot inspect DB dir: " + ec.message());
  if (!directory_exists && !options.create_if_missing) {
    return Status::error(ErrorCode::InvalidOption, "database directory does not exist and create_if_missing is false");
  }
  if (directory_exists && !fs::is_directory(path, ec)) {
    return Status::error(ErrorCode::InvalidOption, "database path is not a directory");
  }
  if (!directory_exists) {
    fs::create_directories(path, ec);
    if (ec) return Status::error(ErrorCode::IoError, "cannot create DB dir: " + ec.message());
  }
  uint32_t manifest_dim = 0;
  auto lst = impl_->acquire_lock();
  if (!lst) return lst;
  impl_->version = 1; impl_->txid = 1; impl_->manifest_next_node_id = 0; impl_->manifest_next_edge_id = 0;
  auto mst = impl_->read_manifest(&manifest_dim);
  if (!mst) { impl_->release_lock(); return mst; }
  if (manifest_dim != 0 && manifest_dim != options.dimension) {
    impl_->release_lock();
    return Status::error(ErrorCode::DimensionMismatch, "existing DB dimension " + std::to_string(manifest_dim) + " does not match requested " + std::to_string(options.dimension));
  }
  // Interrupted checkpoints may leave complete or partial temporary files.
  // They are never authoritative. Quarantine them after taking the exclusive
  // database lock so operators can inspect them without risking reuse.
  {
    const std::vector<fs::path> stale_temps = {
      fs::path(impl_->data_path.string() + ".tmp"),
      fs::path(impl_->physical_lattice_path.string() + ".tmp"),
      fs::path(impl_->physical_lattice_bin_path.string() + ".tmp"),
      fs::path(impl_->nodeidx_path.string() + ".tmp"),
      fs::path(impl_->manifest_path.string() + ".tmp")
    };
    fs::path quarantine = path / "recovery";
    for (const auto& tmp : stale_temps) {
      std::error_code tec;
      if (!fs::exists(tmp, tec) || tec) continue;
      fs::create_directories(quarantine, tec);
      if (tec) { impl_->release_lock(); return Status::error(ErrorCode::IoError, "cannot create recovery quarantine: " + tec.message()); }
      const auto stamp = std::to_string(platform::current_pid()) + "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
      fs::path dest = quarantine / (tmp.filename().string() + ".orphan-" + stamp);
      fs::rename(tmp, dest, tec);
      if (tec) { impl_->release_lock(); return Status::error(ErrorCode::IoError, "cannot quarantine stale temp file " + tmp.string() + ": " + tec.message()); }
    }
  }
  impl_->nodes.clear(); impl_->edges.clear(); impl_->unresolved_endpoints.clear(); impl_->live_node_count = 0; impl_->live_edge_count = 0; impl_->vector_index.reset(); impl_->maintenance_warning.clear(); impl_->wal_damaged = false;
  auto dst = impl_->load_framed_file(impl_->data_path, false, false);
  if (!dst) { impl_->release_lock(); return dst; }
  auto wst = impl_->load_framed_file(impl_->wal_path, true, true);
  if (!wst) { impl_->release_lock(); return wst; }
  auto endpoint_status = impl_->check_replayed_endpoints();
  if (!endpoint_status) { impl_->release_lock(); return endpoint_status; }
  impl_->rebuild_indexes();
  impl_->load_vector_cache();
  if (impl_->opt.physical_lattice_primary) {
    auto pst = impl_->write_physical_lattice_binary_unlocked(impl_->dense_lattice_cells);
    if (!pst) { impl_->release_lock(); return pst; }
  } else if (impl_->opt.physical_lattice_storage) {
    auto pst = impl_->write_physical_lattice_unlocked();
    if (!pst) { impl_->release_lock(); return pst; }
  }
  auto ow = impl_->open_wal_fd_unlocked();
  if (!ow) { impl_->release_lock(); return ow; }
  auto wm = impl_->write_manifest();
  if (!wm) { impl_->close_wal_fd_unlocked(); impl_->release_lock(); return wm; }
#ifdef GRAPHENEDB_ENABLE_COGNITION
  {
    std::lock_guard report_lock(impl_->cognitive_mu);
    impl_->cognitive_report = {};
    impl_->cognitive_stop = false;
  }
#endif
  impl_->open = true;
  return Status::ok();
}

Status GrapheneDB::close() {
#ifdef GRAPHENEDB_ENABLE_COGNITION
  std::lock_guard lifecycle(impl_->cognitive_lifecycle);
  stop_cognition_unlocked();
#endif
  std::unique_lock lock(impl_->mu);
  if (!impl_->open) return Status::ok();
  auto st = impl_->write_manifest();
  if (!impl_->wal_damaged) impl_->save_vector_cache();
#ifdef GRAPHENEDB_ENABLE_COGNITION
  impl_->reusable.reset();
#endif
  impl_->close_wal_fd_unlocked();
  impl_->open = false;
  impl_->release_lock();
  return st;
}

#ifdef GRAPHENEDB_ENABLE_COGNITION
CognitiveBackgroundReport GrapheneDB::cognition_status() const {
  std::lock_guard lock(impl_->cognitive_mu);
  return impl_->cognitive_report;
}

void GrapheneDB::stop_cognition_unlocked() {
  {
    std::lock_guard lock(impl_->cognitive_mu);
    impl_->cognitive_stop=true;
  }
  impl_->cognitive_cv.notify_all();
  if(impl_->cognitive_thread.joinable())impl_->cognitive_thread.join();
  std::lock_guard lock(impl_->cognitive_mu);
  impl_->cognitive_report.state=CognitiveBackgroundState::Stopped;
  impl_->ontology_result.reset();
  impl_->induction_result.reset();
  impl_->probe_result.reset();
  impl_->audit_result.reset();
}

Status GrapheneDB::stop_cognition() {
  std::lock_guard lifecycle(impl_->cognitive_lifecycle);
  stop_cognition_unlocked();
  return Status::ok();
}

size_t GrapheneDB::cognitive_edge_slots() const {
  std::shared_lock lock(impl_->mu);
  return impl_->edges.size();
}

Status GrapheneDB::check_cognition_mode() const {
  std::shared_lock lock(impl_->mu);
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database closed");
  if (impl_->opt.require_lattice || impl_->opt.physical_lattice_storage ||
      impl_->opt.physical_lattice_primary)
    return Status::error(ErrorCode::UnsupportedMode, "cognition requires optional, non-physical lattice storage");
  return Status::ok();
}

std::vector<uint32_t> GrapheneDB::cognitive_record_ids(const std::string& key,
    const std::string& value, uint64_t snap, size_t limit) const {
  std::shared_lock lock(impl_->mu);
  std::vector<uint32_t> ids;
  const auto it = impl_->metadata_index.find(key + "\x1f" + value);
  if (it == impl_->metadata_index.end()) return ids;
  limit = std::min<size_t>(limit, 4096);
  std::unordered_set<uint32_t> seen;
  for (auto id : it->second) {
    if (id >= impl_->nodes.size()) continue;
    const auto& node = impl_->nodes[id];
    if (!visible_node(node, snap)) continue;
    const auto field = node.metadata.find(key);
    if (field == node.metadata.end() || field->second != value || !seen.insert(id).second) continue;
    ids.push_back(id);
    if (ids.size() > limit) break;
  }
  return ids;
}

Status GrapheneDB::start_cognition(const CognitiveBackgroundOptions& options) {
  return start_worker(options,nullptr);
}

Status GrapheneDB::start_ontology(const OntologyJob& job, uint32_t idle_ms, uint32_t poll_ms) {
  if (!job.valid()) return Status::error(ErrorCode::InvalidOption,"invalid ontology job");
  CognitiveBackgroundOptions options;
  options.idle_ms = idle_ms;
  options.poll_ms = poll_ms;
  return start_worker(options,std::make_shared<const OntologyJob>(job));
}

std::shared_ptr<const OntologyResult> GrapheneDB::ontology_result() const {
  std::shared_lock database(impl_->mu);
  std::lock_guard report(impl_->cognitive_mu);
  auto result = impl_->ontology_result;
  if (!impl_->open || impl_->cognitive_stop || !result ||
      result->snapshot != impl_->version - 1) return {};
  return result;
}

Status GrapheneDB::start_probes(const AdaptiveRequest& q,uint32_t idle_ms,uint32_t poll_ms) {
  return start_probe_worker(q,idle_ms,poll_ms,ProbeMode::Labels);
}

Status GrapheneDB::start_measurements(const AdaptiveRequest& q,uint32_t idle_ms,uint32_t poll_ms) {
  return start_probe_worker(q,idle_ms,poll_ms,ProbeMode::Measurements);
}

Status GrapheneDB::start_audited_measurements(const AdaptiveRequest& q,uint32_t idle_ms,uint32_t poll_ms) {
  return start_probe_worker(q,idle_ms,poll_ms,ProbeMode::Audit);
}

std::shared_ptr<const AuditResult> GrapheneDB::audit_result() const {
  std::shared_lock database(impl_->mu);
  std::lock_guard report(impl_->cognitive_mu);
  auto result = impl_->audit_result;
  if (!impl_->open || impl_->cognitive_stop || !result ||
      result->decision.snapshot != impl_->version - 1) return {};
  return result;
}

Status GrapheneDB::start_probe_worker(const AdaptiveRequest& q,uint32_t idle_ms,
                                      uint32_t poll_ms,ProbeMode mode) {
  auto invalid = [] { return Status::error(ErrorCode::InvalidOption,"invalid adaptive limits"); };
  auto bounded = [](const DiscoveryRequest& w) {
    return w.scope.size() <= 128 && w.as_of.size() <= 64 && OntologyJob{w}.valid();
  };
  if (!q.max_questions || q.max_questions > 32 || !bounded(q.input.answers))
    return invalid();
  for (const auto& w : q.input.alignment.worlds) {
    if (w.negatives.size() > 32 || !bounded(w.request)) return invalid();
    for (const auto& [name,no] : w.negatives)
      if (name.size() > 128 || no.size() > 128) return invalid();
  }
  CognitiveBackgroundOptions options;
  options.idle_ms = idle_ms;
  options.poll_ms = poll_ms;
  return start_worker(options,nullptr,std::make_shared<const AdaptiveRequest>(q),mode);
}

std::shared_ptr<const ProbeResult> GrapheneDB::probe_result() const {
  std::shared_lock database(impl_->mu);
  std::lock_guard report(impl_->cognitive_mu);
  auto result = impl_->probe_result;
  if (!impl_->open || impl_->cognitive_stop || !result ||
      result->snapshot != impl_->version - 1) return {};
  return result;
}

Status GrapheneDB::start_induction(const InductionRequest& q,size_t rounds,
                                  uint32_t idle_ms,uint32_t poll_ms) {
  if (!rounds || rounds > 8 || q.targets.empty() || q.targets.size() > 8 ||
      q.evidence.scope.size() > 128 || q.evidence.as_of.size() > 64)
    return Status::error(ErrorCode::InvalidInput,"invalid induction limits");
  for (const auto& [name,no] : q.targets)
    if (name.size() > 128 || no.size() > 128)
      return Status::error(ErrorCode::InvalidInput,"oversized predicate");
  CognitiveBackgroundOptions options;
  options.idle_ms = idle_ms;
  options.poll_ms = poll_ms;
  return start_worker(options,nullptr,nullptr,ProbeMode::Labels,
                      std::make_shared<const InductionRequest>(q),rounds);
}

std::shared_ptr<const InductionBatch> GrapheneDB::reuse_induction(
    const InductionRequest& q,const std::optional<std::string>& lookup) const {
  return reuse_checked(q,lookup,nullptr);
}

std::shared_ptr<const InductionBatch> GrapheneDB::reuse_corroborated(
    const InductionRequest& q,const Corroboration& policy) const {
  return reuse_checked(q,std::nullopt,&policy);
}

std::shared_ptr<const InductionBatch> GrapheneDB::reuse_checked(
    const InductionRequest& q,const std::optional<std::string>& lookup,
    const Corroboration* policy) const {
  uint64_t version, session;
  {
    std::shared_lock lock(impl_->mu);
    if (!impl_->open) return {};
    version = impl_->version;
    session = impl_->authority_nonce;
    const auto& entry = impl_->reusable;
    if (entry && entry->batch->snapshot == version - 1 &&
        entry->request == q && entry->lookup == lookup &&
        (policy ? entry->policy == *policy : !entry->policy)) return entry->batch;
  }
  // Evidence readers take their own locks. Never infer under the database lock.
  auto batch = std::make_shared<const InductionBatch>(
      policy ? induce_corroborated(*this,q,*policy) :
      lookup ? induce_dated(*this,q,*lookup) : induce(*this,q));
  std::unique_lock lock(impl_->mu);
  if (!impl_->open || impl_->version != version || impl_->authority_nonce != session) return {};
  if (batch->state == DiscoveryState::Complete && batch->snapshot == version - 1) {
    impl_->reusable = std::make_shared<const Impl::ReusableInduction>(
        Impl::ReusableInduction{q,lookup,policy ? std::optional{*policy} : std::nullopt,batch});
  }
  return batch;
}

std::shared_ptr<const InductionBatch> GrapheneDB::induction_result() const {
  std::shared_lock database(impl_->mu);
  std::lock_guard report(impl_->cognitive_mu);
  auto result = impl_->induction_result;
  if (!impl_->open || impl_->cognitive_stop || !result ||
      result->snapshot != impl_->version - 1) return {};
  return result;
}

Status GrapheneDB::start_worker(const CognitiveBackgroundOptions& options,
                               std::shared_ptr<const OntologyJob> job,
                               std::shared_ptr<const AdaptiveRequest> probes,ProbeMode mode,
                               std::shared_ptr<const InductionRequest> induction,size_t rounds) {
  std::lock_guard lifecycle(impl_->cognitive_lifecycle);
  if (auto status = check_cognition_mode(); !status) return status;
  if(impl_->cognitive_thread.joinable())
    return Status::error(ErrorCode::LockBusy,"stop existing cognitive worker first");
  if(options.poll_ms<5||options.poll_ms>60000||options.idle_ms<options.poll_ms||
      options.idle_ms>600000||!options.slice.max_records||options.slice.max_records>4096||
      !options.slice.max_pair_checks||options.slice.max_pair_checks>1000000||
      !options.slice.max_new_rules||options.slice.max_new_rules>4096||
      !options.slice.max_factors||options.slice.max_factors>32||
      !options.slice.max_self_play_steps||options.slice.max_self_play_steps>1000000||
      !options.slice.max_analogy_checks||options.slice.max_analogy_checks>1000000)
    return Status::error(ErrorCode::InvalidOption,"invalid background cognitive limits");
  {
    std::lock_guard lock(impl_->cognitive_mu);
    impl_->cognitive_stop=false;
    impl_->cognitive_report={};
    impl_->cognitive_report.state=CognitiveBackgroundState::Waiting;
  }
  try {
    impl_->cognitive_thread=std::thread([this,options,job,probes,mode,induction,rounds] {
      try {
        using Clock=std::chrono::steady_clock;
        auto changed=Clock::now();
        auto seen=snapshot();
        std::optional<uint64_t> settled;
        detail::InductionSession session;
        auto slice=options.slice;
        slice.max_epochs=1;
        slice.max_new_rules=std::min<size_t>(4,slice.max_new_rules);
        for(;;){
          {
            std::unique_lock lock(impl_->cognitive_mu);
            if(impl_->cognitive_cv.wait_for(lock,std::chrono::milliseconds(options.poll_ms),
                [this]{return impl_->cognitive_stop;}))break;
          }
          const auto current=snapshot();
          const auto now=Clock::now();
          if(current!=seen){
            seen=current;changed=now;settled.reset();
            session = {};
            std::lock_guard lock(impl_->cognitive_mu);
            impl_->cognitive_report.state=CognitiveBackgroundState::Waiting;
            continue;
          }
          if((settled&&*settled==current)||now-changed<std::chrono::milliseconds(options.idle_ms))continue;
          {
            std::lock_guard lock(impl_->cognitive_mu);
            if(impl_->cognitive_stop)break;
            impl_->cognitive_report.state=CognitiveBackgroundState::Learning;
          }
          if (induction) {
            bool more = session.advance(*this,*induction,rounds);
            const auto latest = snapshot();
            changed = Clock::now();
            std::lock_guard lock(impl_->cognitive_mu);
            if (impl_->cognitive_stop) break;
            auto& report = impl_->cognitive_report;
            ++report.cycles;
            if (latest != current || session.result.snapshot != current) {
              session = {};
              ++report.contention_retries;
              report.state = CognitiveBackgroundState::Waiting;
              continue;
            }
            if (session.result.state == DiscoveryState::Invalid) {
              report.last_status = Status::error(ErrorCode::InvalidInput,"invalid induction evidence");
              report.state = CognitiveBackgroundState::Failed;
              break;
            }
            if (more) {
              report.state = CognitiveBackgroundState::Waiting;
              continue;
            }
            settled = current;
            report.state = session.result.saturated ? CognitiveBackgroundState::Quiescent :
                CognitiveBackgroundState::BudgetLimited;
            impl_->induction_result = std::make_shared<InductionBatch>(std::move(session.result));
            continue;
          }
          if (probes) {
            std::shared_ptr<const AuditResult> audit;
            std::shared_ptr<const ProbeResult> result;
            if (mode == ProbeMode::Audit) {
              audit = std::make_shared<AuditResult>(MeasurementAudit::evaluate(*this,*probes));
              result = std::shared_ptr<const ProbeResult>(audit,&audit->decision);
            } else {
              result = std::make_shared<ProbeResult>(mode == ProbeMode::Measurements ?
                  MeasurementProbe::evaluate(*this,*probes) : AdaptiveProbe::evaluate(*this,*probes));
            }
            const auto latest = snapshot();
            std::lock_guard lock(impl_->cognitive_mu);
            if (impl_->cognitive_stop) break;
            auto& report = impl_->cognitive_report;
            ++report.cycles;
            if (latest != current) {
              ++report.contention_retries;
              report.state = CognitiveBackgroundState::Waiting;
              continue;
            }
            if (result->state == ProbeState::Invalid || result->snapshot != current) {
              report.last_status = Status::error(ErrorCode::InvalidInput,"invalid probe evidence");
              report.state = CognitiveBackgroundState::Failed;
              break;
            }
            settled = current;
            report.state = result->state == ProbeState::Exhausted ?
                CognitiveBackgroundState::BudgetLimited : CognitiveBackgroundState::Quiescent;
            if (audit) impl_->audit_result = std::move(audit);
            else impl_->probe_result = std::move(result);
            continue;
          }
          if (job) {
            auto batch = job->run(*this,current);
            auto status = Status::ok();
            if (job->retain_supported && batch->state == DiscoveryState::Complete) {
              {
                std::lock_guard lock(impl_->cognitive_mu);
                if (impl_->cognitive_stop) break;
              }
              status = OntologyMemory::retain(*this,std::get<ChallengeRequest>(job->request),*batch);
            }
            const auto latest = snapshot();
            std::lock_guard lock(impl_->cognitive_mu);
            if (impl_->cognitive_stop) break;
            auto& report = impl_->cognitive_report;
            ++report.cycles;
            if (!status && status.code != ErrorCode::LockBusy) {
              report.last_status = status;
              report.state = CognitiveBackgroundState::Failed;
              break;
            }
            if (!status || latest != current) {
              ++report.contention_retries;
              report.state = CognitiveBackgroundState::Waiting;
              continue;
            }
            settled = current;
            if (batch->state == DiscoveryState::Invalid) {
              report.last_status = Status::error(ErrorCode::InvalidInput,"invalid or stale ontology job");
              report.state = CognitiveBackgroundState::Failed;
              break;
            }
            report.state = batch->state == DiscoveryState::Complete ?
                CognitiveBackgroundState::Quiescent : CognitiveBackgroundState::BudgetLimited;
            impl_->ontology_result = std::move(batch);
            continue;
          }
          CognitiveReport cycle;
          auto status=ModelWorldScheduler().run_cognitive(*this,slice,&cycle);
          // A successful slice can publish multiple nodes. Wait for another
          // idle window before the next slice. No false quiescence after writes.
          changed=Clock::now();
          std::lock_guard lock(impl_->cognitive_mu);
          auto& report=impl_->cognitive_report;
          ++report.cycles;report.total_added+=cycle.added;
          report.total_abstractions_added+=cycle.abstractions_added;
          report.total_analogies_added+=cycle.analogies_added;
          report.total_pair_checks+=cycle.pair_checks;
          report.total_self_play_steps+=cycle.self_play_steps;
          report.total_reviewed_rules+=cycle.reviewed_rules;
          report.last_cycle=cycle;report.last_status=status;
          if(impl_->cognitive_stop)break;
          if(!status){
            if(status.code==ErrorCode::LockBusy){
              ++report.contention_retries;
              report.state=CognitiveBackgroundState::Waiting;
              continue;
            }
            report.state=CognitiveBackgroundState::Failed;
            break;
          }
          if(cycle.added||cycle.abstractions_added||cycle.analogies_added){
            report.state=CognitiveBackgroundState::Waiting;
            continue;
          }
          // Park on the snapshot actually examined, not a later snapshot
          // that might already contain foreground changes.
          settled=cycle.examined_snapshot;
          report.state=cycle.quiescent?CognitiveBackgroundState::Quiescent:
                                      CognitiveBackgroundState::BudgetLimited;
        }
      }catch(const std::exception& e){
        std::lock_guard lock(impl_->cognitive_mu);
        impl_->cognitive_report.last_status=Status::error(ErrorCode::IoError,e.what());
        impl_->cognitive_report.state=CognitiveBackgroundState::Failed;
      }catch(...){
        std::lock_guard lock(impl_->cognitive_mu);
        impl_->cognitive_report.last_status=Status::error(ErrorCode::IoError,"unknown cognitive worker failure");
        impl_->cognitive_report.state=CognitiveBackgroundState::Failed;
      }
    });
  }catch(const std::exception& e){
    std::lock_guard lock(impl_->cognitive_mu);
    impl_->cognitive_report.state=CognitiveBackgroundState::Failed;
    impl_->cognitive_report.last_status=Status::error(ErrorCode::IoError,e.what());
    return impl_->cognitive_report.last_status;
  }
  return Status::ok();
}

#endif
bool GrapheneDB::is_open() const { std::shared_lock lock(impl_->mu); return impl_->open; }
uint64_t GrapheneDB::snapshot() const { std::shared_lock lock(impl_->mu); return impl_->version ? impl_->version - 1 : 0; }
uint32_t GrapheneDB::dimension() const { std::shared_lock lock(impl_->mu); return impl_->opt.dimension; }

Status GrapheneDB::put_node(const NodeInput& input, uint32_t* out_id) {
  if (reserved_cognitive_metadata(input.metadata)) return Status::error(ErrorCode::InvalidInput, "reserved cognitive metadata");
#ifdef GRAPHENEDB_ENABLE_COGNITION
  return put_node_at_snapshot(input,std::nullopt,out_id);
}

Status GrapheneDB::put_node_at_snapshot(const NodeInput& input,
    std::optional<uint64_t> expected, uint32_t* out_id) {
  std::unique_lock lock(impl_->mu,std::defer_lock);
  if (expected) {
    if (!lock.try_lock()) return Status::error(ErrorCode::LockBusy,"cognition yielded to database access");
  } else lock.lock();
#else
  std::unique_lock lock(impl_->mu);
#endif
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
#ifdef GRAPHENEDB_ENABLE_COGNITION
  if (expected && *expected != impl_->version-1)
    return Status::error(ErrorCode::LockBusy,"cognitive snapshot changed");
#endif
  std::string reason;
  if (!impl_->vector_valid(input.vector, &reason)) return Status::error(ErrorCode::DimensionMismatch, reason);
  auto lst = impl_->validate_lattice_node_input(input);
  if (!lst) return lst;
  if (input.content.size() > 16 * 1024 * 1024) return Status::error(ErrorCode::InvalidInput, "content too large");
  Node n;
  n.id = impl_->next_node_id;
  n.content = input.content;
  n.vector = input.vector;
  n.signature = input.signature;
  n.incident = input.incident;
  n.root = input.root; n.symptom = input.symptom; n.impact = input.impact;
  n.lattice = input.lattice;
  n.defect_type = input.defect_type;
  n.created_version = impl_->version;
  n.metadata = input.metadata;
  uint64_t tx = impl_->txid;
  std::vector<std::string> frames = {
    "BEGIN\t" + std::to_string(tx),
    "PUT_NODE\t" + std::to_string(tx) + "\t" + impl_->node_payload(n, "PUT_NODE").substr(std::string("PUT_NODE\t").size()),
    "COMMIT\t" + std::to_string(tx)
  };
  auto st = impl_->append_wal_unlocked(frames);
  if (!st) return st;
  ++impl_->next_node_id;
  ++impl_->version;
  ++impl_->txid;
  impl_->apply_committed_node(n);
  if (out_id) *out_id = n.id;
  Status plst = impl_->opt.physical_lattice_primary ? impl_->write_incremental_physical_lattice_node_unlocked(n) : impl_->write_physical_lattice_unlocked();
  if (!plst) impl_->note_maintenance_failure("physical lattice maintenance", plst);
  auto rst = impl_->maybe_rotate_wal_unlocked();
  if (!rst) impl_->note_maintenance_failure("automatic WAL rotation", rst);
  return Status::ok();
}

namespace {

bool constant_time_key_equal(const std::string& a, const std::string& b) {
  unsigned char diff = static_cast<unsigned char>(a.size() != b.size());
  const size_t n = std::max(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const unsigned char x = i < a.size() ? static_cast<unsigned char>(a[i]) : 0;
    const unsigned char y = i < b.size() ? static_cast<unsigned char>(b[i]) : 0;
    diff |= static_cast<unsigned char>(x ^ y);
  }
  return diff == 0;
}

const char* origin_label(EdgeOrigin origin) {
  switch (origin) {
    case EdgeOrigin::Observed: return "observed";
    case EdgeOrigin::Discovered: return "discovered";
    case EdgeOrigin::Inferred: return "inferred";
    case EdgeOrigin::Reinforced: return "reinforced";
    case EdgeOrigin::Hypothetical: return "hypothetical";
  }
  return "unknown";
}

// Fail-closed provenance gate. Audit keys are reserved: callers cannot supply
// them, so a stamp can only have been written by this function.
void govern_untrusted_origin(EdgeOrigin& origin, std::map<std::string, std::string>& metadata) {
  metadata.erase("origin_requested");
  metadata.erase("origin_policy");
  if (origin != EdgeOrigin::Observed && origin != EdgeOrigin::Discovered) return;
  metadata["origin_requested"] = origin_label(origin);
  metadata["origin_policy"] = "untrusted_demoted_v1";
  origin = EdgeOrigin::Hypothetical;
}

}  // namespace

TrustedAuthority GrapheneDB::issue_authority(const std::string& key) const {
  std::shared_lock lock(impl_->mu);
  if (!impl_->open) return {};
  if (impl_->opt.observed_provenance != ObservedProvenancePolicy::RequireAuthority) return {};
  if (impl_->opt.authority_key.empty()) return {};
  if (!constant_time_key_equal(key, impl_->opt.authority_key)) return {};
  return TrustedAuthority(impl_->authority_nonce);
}

Status GrapheneDB::put_edge(const EdgeInput& raw_input, uint32_t* out_id) {
  if (raw_input.metadata.count("cognition.schema_node.v1"))
    return Status::error(ErrorCode::InvalidInput, "reserved schema binding");
  std::unique_lock lock(impl_->mu);
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
  EdgeInput governed_edge;
  const EdgeInput* input_ptr = &raw_input;
  if (impl_->opt.observed_provenance == ObservedProvenancePolicy::RequireAuthority &&
      !(raw_input.authority && raw_input.authority->matches(impl_->authority_nonce))) {
    governed_edge = raw_input;
    govern_untrusted_origin(governed_edge.origin, governed_edge.metadata);
    input_ptr = &governed_edge;
  }
  const EdgeInput& input = *input_ptr;
  uint64_t snap = impl_->version - 1;
  if (input.from >= impl_->nodes.size() || input.to >= impl_->nodes.size() || !visible_node(impl_->nodes[input.from], snap) || !visible_node(impl_->nodes[input.to], snap)) {
    return Status::error(ErrorCode::EdgeInvalid, "edge endpoints must exist and be visible");
  }
  if (!std::isfinite(input.confidence) || input.confidence < 0.0 || input.confidence > 1.0) return Status::error(ErrorCode::InvalidInput, "confidence must be between 0 and 1");
  auto lst = impl_->validate_lattice_edge_input(input, snap);
  if (!lst) return lst;
  Edge e;
  e.id = impl_->next_edge_id;
  e.from = input.from; e.to = input.to; e.origin = input.origin; e.role = input.role; e.confidence = input.confidence;
  e.bond_type = input.bond_type; e.defect_type = input.defect_type; e.layer_coupling = input.layer_coupling; e.bond_strength = input.bond_strength;
  e.created_version = impl_->version;
  e.metadata = input.metadata;
  uint64_t tx = impl_->txid;
  std::vector<std::string> frames = {"BEGIN\t" + std::to_string(tx), "PUT_EDGE\t" + std::to_string(tx) + "\t" + impl_->edge_payload(e, "PUT_EDGE").substr(std::string("PUT_EDGE\t").size()), "COMMIT\t" + std::to_string(tx)};
  auto st = impl_->append_wal_unlocked(frames);
  if (!st) return st;
  ++impl_->next_edge_id;
  ++impl_->version;
  ++impl_->txid;
  impl_->apply_committed_edge(e);
  if (out_id) *out_id = e.id;
  auto plst = impl_->write_physical_lattice_unlocked();
  if (!plst) impl_->note_maintenance_failure("physical lattice maintenance", plst);
  auto rst = impl_->maybe_rotate_wal_unlocked();
  if (!rst) impl_->note_maintenance_failure("automatic WAL rotation", rst);
  return Status::ok();
}

Status GrapheneDB::put_batch(const BatchInput& raw_input, BatchResult* out) {
  std::unique_lock lock(impl_->mu);
  for (const auto& e : raw_input.edges)
    if (e.metadata.count("cognition.schema_node.v1"))
      return Status::error(ErrorCode::InvalidInput, "reserved schema binding");
  return put_batch_locked(raw_input, out);
}

Status GrapheneDB::put_relation_batch(BatchInput& batch,
    const std::vector<std::pair<bool,bool>>& local, uint64_t expected, BatchResult* out) {
  std::unique_lock lock(impl_->mu);
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
  if (impl_->version - 1 != expected)
    return Status::error(ErrorCode::LockBusy, "relation snapshot changed; retry batch");
  if (local.size() != batch.edges.size() ||
      batch.nodes.size() > UINT32_MAX - impl_->next_node_id ||
      batch.edges.size() > UINT32_MAX - impl_->next_edge_id)
    return Status::error(ErrorCode::InvalidInput, "invalid relation batch size");
  for (size_t i = 0; i < local.size(); ++i) {
    auto& edge = batch.edges[i];
    const auto [from, to] = local[i];
    if ((from && edge.from >= batch.nodes.size()) || (to && edge.to >= batch.nodes.size()))
      return Status::error(ErrorCode::InvalidInput, "invalid local relation endpoint");
    if (from) edge.from += impl_->next_node_id;
    if (to) edge.to += impl_->next_node_id;
  }
  return put_batch_locked(batch, out);
}

Status GrapheneDB::put_batch_locked(const BatchInput& raw_input, BatchResult* out) {
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
  for (const auto& node : raw_input.nodes)
    if (reserved_cognitive_metadata(node.metadata)) return Status::error(ErrorCode::InvalidInput, "reserved cognitive metadata");
  BatchInput governed_batch;
  const BatchInput* batch_ptr = &raw_input;
  if (impl_->opt.observed_provenance == ObservedProvenancePolicy::RequireAuthority) {
    const bool batch_trusted =
        raw_input.authority && raw_input.authority->matches(impl_->authority_nonce);
    governed_batch = raw_input;
    for (auto& edge : governed_batch.edges) {
      const bool edge_trusted =
          batch_trusted || (edge.authority && edge.authority->matches(impl_->authority_nonce));
      if (!edge_trusted) govern_untrusted_origin(edge.origin, edge.metadata);
    }
    batch_ptr = &governed_batch;
  }
  const BatchInput& input = *batch_ptr;
  if (input.nodes.empty() && input.edges.empty() && input.delete_node_ids.empty()) {
    if (out) *out = {};
    return Status::ok();
  }

  std::vector<Node> new_nodes;
  std::vector<Edge> new_edges;
  new_nodes.reserve(input.nodes.size());
  new_edges.reserve(input.edges.size());
  std::unordered_set<uint32_t> batch_node_ids;
  std::unordered_set<std::string> batch_lattice_keys;

  auto lattice_key = [](const LatticeCoord& c) {
    return std::to_string(c.q) + "," + std::to_string(c.r) + "," + std::to_string(c.layer);
  };

  std::unordered_set<uint32_t> deleted_ids;
  uint64_t next_version = impl_->version;
  std::vector<std::pair<uint32_t, uint64_t>> deletions;
  for (uint32_t id : input.delete_node_ids) {
    if (!deleted_ids.insert(id).second)
      return Status::error(ErrorCode::InvalidInput, "duplicate batch deletion");
    if (id >= impl_->nodes.size() || !visible_node(impl_->nodes[id], impl_->version - 1))
      return Status::error(ErrorCode::NodeNotFound, "batch deletion must reference a visible node");
    if (impl_->nodes[id].metadata.count("cognition.ontology.v1"))
      return Status::error(ErrorCode::InvalidInput, "immutable schema");
    deletions.emplace_back(id, next_version++);
  }
  uint32_t next_node = impl_->next_node_id;
  for (const auto& ni : input.nodes) {
    std::string reason;
    if (!impl_->vector_valid(ni.vector, &reason)) return Status::error(ErrorCode::DimensionMismatch, reason);
    if (ni.content.size() > 16 * 1024 * 1024) return Status::error(ErrorCode::InvalidInput, "content too large");
    if (impl_->opt.require_lattice && !ni.lattice) return Status::error(ErrorCode::InvalidInput, "lattice coordinate required");
    if (ni.lattice) {
      if (auto existing = impl_->lattice_nodes.find(*ni.lattice); existing != impl_->lattice_nodes.end() && !deleted_ids.count(existing->second)) return Status::error(ErrorCode::InvalidInput, "duplicate lattice coordinate");
      if (!batch_lattice_keys.insert(lattice_key(*ni.lattice)).second) return Status::error(ErrorCode::InvalidInput, "duplicate lattice coordinate in batch");
      if (impl_->opt.physical_lattice_primary) {
        uint64_t ignored = 0;
        auto pst = impl_->physical_absolute_ordinal_unlocked(*ni.lattice, &ignored);
        if (!pst) return pst;
      }
    }
    Node n;
    n.id = next_node++;
    n.content = ni.content;
    n.vector = ni.vector;
    n.signature = ni.signature;
    n.incident = ni.incident;
    n.root = ni.root; n.symptom = ni.symptom; n.impact = ni.impact;
    n.metadata = ni.metadata;
    n.lattice = ni.lattice;
    n.defect_type = ni.defect_type;
    n.created_version = next_version++;
    new_nodes.push_back(n);
    batch_node_ids.insert(n.id);
  }

  auto node_visible_in_batch = [&](uint32_t id) {
    uint64_t snap = impl_->version - 1;
    if (deleted_ids.count(id)) return false;
    if (id < impl_->nodes.size() && visible_node(impl_->nodes[id], snap)) return true;
    return batch_node_ids.count(id) > 0;
  };
  auto node_for_batch = [&](uint32_t id) -> const Node* {
    if (id < impl_->nodes.size()) {
      uint64_t snap = impl_->version - 1;
      if (visible_node(impl_->nodes[id], snap)) return &impl_->nodes[id];
    }
    for (const auto& n : new_nodes) if (n.id == id) return &n;
    return nullptr;
  };

  uint32_t next_edge = impl_->next_edge_id;
  for (const auto& ei : input.edges) {
    if (!node_visible_in_batch(ei.from) || !node_visible_in_batch(ei.to)) {
      return Status::error(ErrorCode::EdgeInvalid, "edge endpoints must exist and be visible");
    }
    if (!std::isfinite(ei.confidence) || ei.confidence < 0.0 || ei.confidence > 1.0) return Status::error(ErrorCode::InvalidInput, "confidence must be between 0 and 1");
    if (!std::isfinite(ei.bond_strength) || ei.bond_strength < 0.0 || ei.bond_strength > 1.0) return Status::error(ErrorCode::InvalidInput, "bond_strength must be between 0 and 1");
    if (is_lattice_bond(ei.bond_type)) {
      auto bond_status = Impl::validate_lattice_bond(ei, node_for_batch(ei.from), node_for_batch(ei.to));
      if (!bond_status) return bond_status;
    }
    Edge e;
    e.id = next_edge++;
    e.from = ei.from; e.to = ei.to; e.origin = ei.origin; e.role = ei.role; e.confidence = ei.confidence;
    e.metadata = ei.metadata;
    e.bond_type = ei.bond_type; e.defect_type = ei.defect_type; e.layer_coupling = ei.layer_coupling; e.bond_strength = ei.bond_strength;
    e.created_version = next_version++;
    new_edges.push_back(e);
  }

  uint64_t tx = impl_->txid;
  std::vector<std::string> frames;
  for (const auto& deletion : deletions) impl_->prepare_retirement(deletion.first);
  frames.reserve(2 + deletions.size() + new_nodes.size() + new_edges.size());
  frames.push_back("BEGIN\t" + std::to_string(tx));
  for (const auto& [id, version] : deletions) frames.push_back("DELETE_NODE\t" + std::to_string(tx) + "\t" + std::to_string(id) + "\t" + std::to_string(version));
  for (const auto& n : new_nodes) frames.push_back("PUT_NODE\t" + std::to_string(tx) + "\t" + impl_->node_payload(n, "PUT_NODE").substr(std::string("PUT_NODE\t").size()));
  for (const auto& e : new_edges) frames.push_back("PUT_EDGE\t" + std::to_string(tx) + "\t" + impl_->edge_payload(e, "PUT_EDGE").substr(std::string("PUT_EDGE\t").size()));
  frames.push_back("COMMIT\t" + std::to_string(tx));
  auto st = impl_->append_wal_unlocked(frames);
  if (!st) return st;

  ++impl_->txid;
  impl_->next_node_id = next_node;
  impl_->next_edge_id = next_edge;
  impl_->version = next_version;
  for (const auto& [id, version] : deletions) impl_->apply_committed_delete(id, version);
  impl_->apply_committed_nodes(new_nodes);
  for (const auto& e : new_edges) impl_->apply_committed_edge(e);
  if (out) {
    out->node_ids.clear();
    out->edge_ids.clear();
    for (const auto& n : new_nodes) out->node_ids.push_back(n.id);
    for (const auto& e : new_edges) out->edge_ids.push_back(e.id);
  }
  auto plst = impl_->write_physical_lattice_unlocked();
  if (!plst) impl_->note_maintenance_failure("physical lattice maintenance", plst);
  auto rst = impl_->maybe_rotate_wal_unlocked();
  if (!rst) impl_->note_maintenance_failure("automatic WAL rotation", rst);
  return Status::ok();
}

Status GrapheneDB::put_extraction(const ExtractionInput& raw_input, ExtractionResult* out) {
  std::unique_lock lock(impl_->mu);
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
  for (const auto& node : raw_input.nodes)
    if (reserved_cognitive_metadata(node.metadata)) return Status::error(ErrorCode::InvalidInput, "reserved cognitive metadata");
  ExtractionInput governed_extraction;
  const ExtractionInput* extraction_ptr = &raw_input;
  if (impl_->opt.observed_provenance == ObservedProvenancePolicy::RequireAuthority &&
      !(raw_input.authority && raw_input.authority->matches(impl_->authority_nonce))) {
    governed_extraction = raw_input;
    for (auto& relation : governed_extraction.relations) {
      govern_untrusted_origin(relation.origin, relation.metadata);
    }
    extraction_ptr = &governed_extraction;
  }
  const ExtractionInput& input = *extraction_ptr;
  if (input.schema_version != kExtractionSchemaVersion) return Status::error(ErrorCode::UnsupportedMode, "unsupported extraction schema version");
  if (input.source_id.empty()) return Status::error(ErrorCode::InvalidInput, "source_id is required");
  if (input.nodes.empty() && input.relations.empty()) {
    if (out) *out = {};
    return Status::ok();
  }

  auto scoped_external = [&](const std::string& external_id) {
    return input.source_id + "\x1e" + external_id;
  };
  auto metadata_key = [](const std::string& key, const std::string& value) {
    return key + "\x1f" + value;
  };
  uint64_t snap = impl_->version - 1;
  auto find_existing_external = [&](const std::string& scoped) -> std::optional<uint32_t> {
    auto it = impl_->metadata_index.find(metadata_key("graphene_scoped_external_id", scoped));
    if (it == impl_->metadata_index.end()) return std::nullopt;
    for (uint32_t id : it->second) {
      if (id < impl_->nodes.size() && visible_node(impl_->nodes[id], snap)) return id;
    }
    return std::nullopt;
  };
  auto user_metadata_matches =
      [](const std::map<std::string, std::string>& stored,
         const std::map<std::string, std::string>& requested) {
        size_t stored_user_entries = 0;
        for (const auto& [key, value] : stored) {
          if (key.rfind("graphene_", 0) == 0) continue;
          ++stored_user_entries;
          const auto requested_it = requested.find(key);
          if (requested_it == requested.end() ||
              requested_it->second != value) {
            return false;
          }
        }
        return stored_user_entries == requested.size();
      };
  auto metadata_optional_matches =
      [](const std::map<std::string, std::string>& stored,
         const std::string& key, const std::string& requested) {
        const auto it = stored.find(key);
        if (requested.empty()) return it == stored.end();
        return it != stored.end() && it->second == requested;
      };

  std::unordered_set<std::string> input_ids;
  std::unordered_map<std::string, uint32_t> external_to_node_id;
  std::vector<uint32_t> existing_node_ids;
  std::vector<Node> new_nodes;
  std::vector<Edge> new_edges;
  std::unordered_set<std::string> batch_lattice_keys;
  std::unordered_map<std::string, const ExtractionRelation*> batch_relations;

  auto lattice_key = [](const LatticeCoord& c) {
    return std::to_string(c.q) + "," + std::to_string(c.r) + "," + std::to_string(c.layer);
  };
  auto lattice_occupied = [&](const LatticeCoord& c) {
    return impl_->lattice_nodes.find(c) != impl_->lattice_nodes.end() || batch_lattice_keys.count(lattice_key(c)) > 0;
  };
  uint32_t placement_probe = 0;
  auto next_open_lattice = [&]() {
    while (true) {
      LatticeCoord c{static_cast<int32_t>(placement_probe++), 0, input.layer};
      if (!lattice_occupied(c)) return c;
    }
  };

  uint32_t next_node = impl_->next_node_id;
  uint64_t next_version = impl_->version;
  for (uint32_t i = 0; i < input.nodes.size(); ++i) {
    const auto& en = input.nodes[i];
    if (en.external_id.empty()) return Status::error(ErrorCode::InvalidInput, "extraction node external_id is required");
    if (!input_ids.insert(en.external_id).second) return Status::error(ErrorCode::InvalidInput, "duplicate extraction external_id");
    std::string scoped = scoped_external(en.external_id);
    auto existing = find_existing_external(scoped);
    if (existing) {
      if (!input.idempotent) return Status::error(ErrorCode::InvalidInput, "extraction external_id already exists");
      const auto& stored = impl_->nodes[*existing];
      const uint64_t expected_signature =
          en.signature ? en.signature : input.signature;
      const uint32_t expected_incident =
          en.incident ? en.incident : input.incident;
      const bool role_matches =
          stored.root == (en.role == ExtractionRole::Root) &&
          stored.symptom == (en.role == ExtractionRole::Symptom) &&
          stored.impact == (en.role == ExtractionRole::Impact);
      if (stored.content != en.content || !std::ranges::equal(impl_->vector_of(stored), en.vector) ||
          stored.signature != expected_signature ||
          stored.incident != expected_incident || !role_matches ||
          stored.defect_type != en.defect_type ||
          !metadata_optional_matches(stored.metadata, "graphene_source_uri",
                                     input.source_uri) ||
          !user_metadata_matches(stored.metadata, en.metadata)) {
        return Status::error(
            ErrorCode::InvalidInput,
            "extraction node idempotency conflict for external_id '" +
                en.external_id + "'");
      }
      external_to_node_id[en.external_id] = *existing;
      existing_node_ids.push_back(*existing);
      continue;
    }

    NodeInput ni;
    ni.content = en.content;
    ni.vector = en.vector;
    ni.signature = en.signature ? en.signature : input.signature;
    ni.incident = en.incident ? en.incident : input.incident;
    ni.root = en.role == ExtractionRole::Root;
    ni.symptom = en.role == ExtractionRole::Symptom;
    ni.impact = en.role == ExtractionRole::Impact;
    ni.metadata = en.metadata;
    ni.metadata["graphene_source_id"] = input.source_id;
    ni.metadata["graphene_external_id"] = en.external_id;
    ni.metadata["graphene_scoped_external_id"] = scoped;
    ni.metadata["graphene_ingest"] = "extraction-v1";
    ni.metadata["graphene_extraction_schema"] = std::to_string(input.schema_version);
    if (!input.source_uri.empty()) ni.metadata["graphene_source_uri"] = input.source_uri;
    if (!input.extraction_run_id.empty()) ni.metadata["graphene_extraction_run_id"] = input.extraction_run_id;
    ni.lattice = en.lattice;
    if (!ni.lattice && input.place_missing_lattice) ni.lattice = next_open_lattice();
    ni.defect_type = en.defect_type;

    std::string reason;
    if (!impl_->vector_valid(ni.vector, &reason)) return Status::error(ErrorCode::DimensionMismatch, reason);
    if (ni.content.size() > 16 * 1024 * 1024) return Status::error(ErrorCode::InvalidInput, "content too large");
    if (impl_->opt.require_lattice && !ni.lattice) return Status::error(ErrorCode::InvalidInput, "lattice coordinate required");
    if (ni.lattice) {
      if (impl_->lattice_nodes.find(*ni.lattice) != impl_->lattice_nodes.end()) return Status::error(ErrorCode::InvalidInput, "duplicate lattice coordinate");
      if (!batch_lattice_keys.insert(lattice_key(*ni.lattice)).second) return Status::error(ErrorCode::InvalidInput, "duplicate lattice coordinate in extraction");
      if (impl_->opt.physical_lattice_primary) {
        uint64_t ignored = 0;
        auto pst = impl_->physical_absolute_ordinal_unlocked(*ni.lattice, &ignored);
        if (!pst) return pst;
      }
    }

    Node n;
    n.id = next_node++;
    n.content = ni.content;
    n.vector = ni.vector;
    n.signature = ni.signature;
    n.incident = ni.incident;
    n.root = ni.root; n.symptom = ni.symptom; n.impact = ni.impact;
    n.metadata = ni.metadata;
    n.lattice = ni.lattice;
    n.defect_type = ni.defect_type;
    n.created_version = next_version++;
    external_to_node_id[en.external_id] = n.id;
    new_nodes.push_back(n);
  }

  for (const auto& rel : input.relations) {
    if (rel.from_external_id.empty() || rel.to_external_id.empty()) return Status::error(ErrorCode::InvalidInput, "relation endpoints require external IDs");
    if (external_to_node_id.find(rel.from_external_id) == external_to_node_id.end()) {
      auto existing = find_existing_external(scoped_external(rel.from_external_id));
      if (existing) {
        external_to_node_id.emplace(rel.from_external_id, *existing);
      }
    }
    if (external_to_node_id.find(rel.to_external_id) == external_to_node_id.end()) {
      auto existing = find_existing_external(scoped_external(rel.to_external_id));
      if (existing) {
        external_to_node_id.emplace(rel.to_external_id, *existing);
      }
    }
    auto from_it = external_to_node_id.find(rel.from_external_id);
    auto to_it = external_to_node_id.find(rel.to_external_id);
    if (from_it == external_to_node_id.end() || to_it == external_to_node_id.end()) return Status::error(ErrorCode::EdgeInvalid, "relation endpoint external_id not found");

    std::string relation_key = input.source_id + "\x1e" + rel.from_external_id + "\x1e" + rel.to_external_id + "\x1e" + std::to_string(static_cast<int>(rel.role));
    if (input.idempotent) {
      const auto [batch_it, inserted] =
          batch_relations.emplace(relation_key, &rel);
      if (!inserted) {
        const ExtractionRelation& prior = *batch_it->second;
        if (prior.origin != rel.origin || prior.confidence != rel.confidence ||
            prior.evidence_id != rel.evidence_id ||
            prior.evidence_uri != rel.evidence_uri ||
            prior.evidence_text != rel.evidence_text ||
            prior.metadata != rel.metadata ||
            prior.bond_type != rel.bond_type ||
            prior.defect_type != rel.defect_type ||
            prior.layer_coupling != rel.layer_coupling ||
            prior.bond_strength != rel.bond_strength) {
          return Status::error(
              ErrorCode::InvalidInput,
              "extraction relation idempotency conflict within request for '" +
                  rel.from_external_id + "' -> '" + rel.to_external_id +
                  "'");
        }
        continue;
      }
      const Edge* existing_relation = nullptr;
      const auto relation_it = impl_->relation_index.find(relation_key);
      if (relation_it != impl_->relation_index.end()) {
        for (uint32_t edge_id : relation_it->second) {
          if (edge_id < impl_->edges.size() &&
              visible_edge(impl_->edges[edge_id], impl_->nodes, snap)) {
            existing_relation = &impl_->edges[edge_id];
            break;
          }
        }
      }
      if (existing_relation) {
        const bool evidence_matches =
            metadata_optional_matches(existing_relation->metadata,
                                      "graphene_evidence_id",
                                      rel.evidence_id) &&
            metadata_optional_matches(existing_relation->metadata,
                                      "graphene_evidence_uri",
                                      rel.evidence_uri) &&
            metadata_optional_matches(existing_relation->metadata,
                                      "graphene_evidence_text",
                                      rel.evidence_text);
        if (existing_relation->from != from_it->second ||
            existing_relation->to != to_it->second ||
            existing_relation->origin != rel.origin ||
            existing_relation->role != rel.role ||
            !matches_stored_number(existing_relation->confidence, rel.confidence) ||
            existing_relation->bond_type != rel.bond_type ||
            existing_relation->defect_type != rel.defect_type ||
            existing_relation->layer_coupling != rel.layer_coupling ||
            !matches_stored_number(existing_relation->bond_strength, rel.bond_strength) ||
            !metadata_optional_matches(existing_relation->metadata,
                                       "graphene_source_uri",
                                       input.source_uri) ||
            !evidence_matches ||
            !user_metadata_matches(existing_relation->metadata,
                                   rel.metadata)) {
          return Status::error(
              ErrorCode::InvalidInput,
              "extraction relation idempotency conflict for '" +
                  rel.from_external_id + "' -> '" + rel.to_external_id +
                  "'");
        }
        continue;
      }
    }

    auto node_for_batch = [&](uint32_t id) -> const Node* {
      if (id < impl_->nodes.size() && visible_node(impl_->nodes[id], snap)) return &impl_->nodes[id];
      for (const auto& n : new_nodes) if (n.id == id) return &n;
      return nullptr;
    };

    EdgeInput ei;
    ei.from = from_it->second;
    ei.to = to_it->second;
    ei.origin = rel.origin;
    ei.role = rel.role;
    ei.confidence = rel.confidence;
    if (rel.metadata.count("cognition.schema_node.v1"))
      return Status::error(ErrorCode::InvalidInput, "reserved schema binding");
    ei.metadata = rel.metadata;
    ei.metadata["graphene_source_id"] = input.source_id;
    ei.metadata["graphene_relation_key"] = relation_key;
    ei.metadata["graphene_ingest"] = "extraction-v1";
    ei.metadata["graphene_extraction_schema"] = std::to_string(input.schema_version);
    if (!input.source_uri.empty()) ei.metadata["graphene_source_uri"] = input.source_uri;
    if (!input.extraction_run_id.empty()) ei.metadata["graphene_extraction_run_id"] = input.extraction_run_id;
    if (!rel.evidence_id.empty()) ei.metadata["graphene_evidence_id"] = rel.evidence_id;
    if (!rel.evidence_uri.empty()) ei.metadata["graphene_evidence_uri"] = rel.evidence_uri;
    if (!rel.evidence_text.empty()) ei.metadata["graphene_evidence_text"] = rel.evidence_text;
    ei.bond_type = rel.bond_type;
    ei.defect_type = rel.defect_type;
    ei.layer_coupling = rel.layer_coupling;
    ei.bond_strength = rel.bond_strength;

    if (!std::isfinite(ei.confidence) || ei.confidence < 0.0 || ei.confidence > 1.0) return Status::error(ErrorCode::InvalidInput, "confidence must be between 0 and 1");
    if (!std::isfinite(ei.bond_strength) || ei.bond_strength < 0.0 || ei.bond_strength > 1.0) return Status::error(ErrorCode::InvalidInput, "bond_strength must be between 0 and 1");
    if (is_lattice_bond(ei.bond_type)) {
      auto bond_status = Impl::validate_lattice_bond(ei, node_for_batch(ei.from), node_for_batch(ei.to));
      if (!bond_status) return bond_status;
    }

    Edge e;
    e.id = impl_->next_edge_id + static_cast<uint32_t>(new_edges.size());
    e.from = ei.from; e.to = ei.to; e.origin = ei.origin; e.role = ei.role; e.confidence = ei.confidence;
    e.metadata = ei.metadata;
    e.bond_type = ei.bond_type; e.defect_type = ei.defect_type; e.layer_coupling = ei.layer_coupling; e.bond_strength = ei.bond_strength;
    e.created_version = next_version++;
    new_edges.push_back(e);
  }

  if (new_nodes.empty() && new_edges.empty()) {
    if (out) {
      out->external_to_node_id = std::move(external_to_node_id);
      out->existing_node_ids = std::move(existing_node_ids);
    }
    return Status::ok();
  }

  uint64_t tx = impl_->txid;
  std::vector<std::string> frames;
  frames.reserve(2 + new_nodes.size() + new_edges.size());
  frames.push_back("BEGIN\t" + std::to_string(tx));
  for (const auto& n : new_nodes) frames.push_back("PUT_NODE\t" + std::to_string(tx) + "\t" + impl_->node_payload(n, "PUT_NODE").substr(std::string("PUT_NODE\t").size()));
  for (const auto& e : new_edges) frames.push_back("PUT_EDGE\t" + std::to_string(tx) + "\t" + impl_->edge_payload(e, "PUT_EDGE").substr(std::string("PUT_EDGE\t").size()));
  frames.push_back("COMMIT\t" + std::to_string(tx));
  auto st = impl_->append_wal_unlocked(frames);
  if (!st) return st;

  ++impl_->txid;
  impl_->next_node_id = next_node;
  impl_->next_edge_id += static_cast<uint32_t>(new_edges.size());
  impl_->version = next_version;
  impl_->apply_committed_nodes(new_nodes);
  for (const auto& e : new_edges) impl_->apply_committed_edge(e);
  if (out) {
    out->external_to_node_id = std::move(external_to_node_id);
    out->existing_node_ids = std::move(existing_node_ids);
    out->inserted_node_ids.clear();
    out->inserted_edge_ids.clear();
    for (const auto& n : new_nodes) out->inserted_node_ids.push_back(n.id);
    for (const auto& e : new_edges) out->inserted_edge_ids.push_back(e.id);
  }
  auto plst = impl_->write_physical_lattice_unlocked();
  if (!plst) impl_->note_maintenance_failure("physical lattice maintenance", plst);
  auto rst = impl_->maybe_rotate_wal_unlocked();
  if (!rst) impl_->note_maintenance_failure("automatic WAL rotation", rst);
  return Status::ok();
}

Status GrapheneDB::delete_node(uint32_t id) {
  std::unique_lock lock(impl_->mu);
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
  uint64_t snap = impl_->version - 1;
  if (id >= impl_->nodes.size() || !visible_node(impl_->nodes[id], snap)) return Status::error(ErrorCode::NodeNotFound, "node not found or already deleted");
  if (impl_->nodes[id].metadata.count("cognition.ontology.v1"))
    return Status::error(ErrorCode::InvalidInput, "immutable schema");
  impl_->prepare_retirement(id);
  uint64_t delver = impl_->version;
  uint64_t tx = impl_->txid;
  std::vector<std::string> frames = {"BEGIN\t" + std::to_string(tx), "DELETE_NODE\t" + std::to_string(tx) + "\t" + std::to_string(id) + "\t" + std::to_string(delver), "COMMIT\t" + std::to_string(tx)};
  auto st = impl_->append_wal_unlocked(frames);
  if (!st) return st;
  ++impl_->version;
  ++impl_->txid;
  impl_->apply_committed_delete(id, delver);
  auto plst = impl_->write_physical_lattice_unlocked();
  if (!plst) impl_->note_maintenance_failure("physical lattice maintenance", plst);
  auto rst = impl_->maybe_rotate_wal_unlocked();
  if (!rst) impl_->note_maintenance_failure("automatic WAL rotation", rst);
  return Status::ok();
}

uint32_t GrapheneDB::next_node_id() const {
  std::shared_lock lock(impl_->mu);
  return impl_->next_node_id;
}

uint32_t GrapheneDB::next_edge_id() const {
  std::shared_lock lock(impl_->mu);
  return impl_->next_edge_id;
}

size_t GrapheneDB::node_count(uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  uint64_t current = impl_->version - 1;
  if (snap == kInfVersion || snap == current) return impl_->live_node_count;
  size_t c = 0; for (const auto& n : impl_->nodes) if (visible_node(n, snap)) ++c; return c;
}

size_t GrapheneDB::edge_count(uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  uint64_t current = impl_->version - 1;
  if (snap == kInfVersion || snap == current) return impl_->live_edge_count;
  size_t c = 0; for (const auto& e : impl_->edges) if (visible_edge(e, impl_->nodes, snap)) ++c; return c;
}

std::vector<uint32_t> GrapheneDB::metadata_search(const std::string& key, const std::string& value, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  if (snap == kInfVersion) snap = impl_->version - 1;
  std::vector<uint32_t> out;
  auto it = impl_->metadata_index.find(key + "\x1f" + value);
  if (it == impl_->metadata_index.end()) return out;
  std::unordered_set<uint32_t> seen;
  for (uint32_t id : it->second) {
    if (seen.insert(id).second && id < impl_->nodes.size() && visible_node(impl_->nodes[id], snap)) out.push_back(id);
  }
  return out;
}

std::vector<uint32_t> GrapheneDB::lattice_neighbors(uint32_t node_id, uint32_t max_hops, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  if (snap == kInfVersion) snap = impl_->version - 1;
  std::vector<uint32_t> out;
  if (max_hops == 0 || node_id >= impl_->nodes.size() || !visible_node(impl_->nodes[node_id], snap)) return out;
  std::vector<std::pair<uint32_t, uint32_t>> queue{{node_id, 0}};
  std::unordered_set<uint32_t> seen{node_id};
  for (size_t qi = 0; qi < queue.size(); ++qi) {
    auto [cur, depth] = queue[qi];
    if (depth >= max_hops) continue;
    if (impl_->dense_lattice_enabled()) {
      auto oit = impl_->dense_lattice_ordinal_by_node.find(cur);
      if (oit == impl_->dense_lattice_ordinal_by_node.end()) continue;
      const auto& cell = impl_->dense_lattice_cells[oit->second];
      for (uint32_t next : cell.neighbor_nodes) {
        if (next == UINT32_MAX || next >= impl_->nodes.size() || !visible_node(impl_->nodes[next], snap)) continue;
        if (seen.insert(next).second) {
          out.push_back(next);
          queue.push_back({next, depth + 1});
        }
      }
      continue;
    }
    auto it = impl_->lattice_edges.find(cur);
    if (it == impl_->lattice_edges.end()) continue;
    for (uint32_t eid : it->second) {
      if (eid >= impl_->edges.size() || !visible_edge(impl_->edges[eid], impl_->nodes, snap)) continue;
      const auto& e = impl_->edges[eid];
      uint32_t next = e.from == cur ? e.to : e.from;
      if (seen.insert(next).second) {
        out.push_back(next);
        queue.push_back({next, depth + 1});
      }
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::vector<uint32_t> GrapheneDB::lattice_neighborhood(uint32_t node_id, NeighborhoodKind kind, uint32_t max_hops, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  if (!impl_->open || max_hops == 0) return {};
  const uint64_t current = impl_->version - 1;
  if (snap == kInfVersion) snap = current;
  if (snap > current || node_id >= impl_->nodes.size() ||
      !visible_node(impl_->nodes[node_id], snap) || !impl_->nodes[node_id].lattice)
    return {};
  if (kind != NeighborhoodKind::Geometric && kind != NeighborhoodKind::Bonded &&
      kind != NeighborhoodKind::DirectedBonded) return {};

  // The live coordinate map only describes the current snapshot. For older
  // retained snapshots reconstruct the coordinate view once, so deletion and
  // coordinate reuse cannot change which cell a historical query visits.
  decltype(impl_->lattice_nodes) historical;
  const auto* cells = &impl_->lattice_nodes;
  if (kind == NeighborhoodKind::Geometric && snap != current) {
    for (const auto& n : impl_->nodes) {
      if (n.lattice && visible_node(n, snap)) historical.emplace(*n.lattice, n.id);
    }
    cells = &historical;
  }

  std::vector<uint32_t> result;
  std::vector<std::pair<uint32_t, uint32_t>> queue{{node_id, 0}};
  std::unordered_set<uint32_t> seen{node_id};
  for (size_t i = 0; i < queue.size(); ++i) {
    const auto id = queue[i].first;
    const auto depth = queue[i].second;
    if (depth >= max_hops) continue;
    auto visit = [&](uint32_t next) {
      if (next < impl_->nodes.size() && visible_node(impl_->nodes[next], snap) &&
          impl_->nodes[next].lattice && seen.insert(next).second) {
        result.push_back(next);
        queue.emplace_back(next, depth + 1);
      }
    };
    if (kind == NeighborhoodKind::Geometric) {
      for (const auto& coord : Impl::hex_neighbor_coords(*impl_->nodes[id].lattice)) {
        if (!coord) continue;
        const auto it = cells->find(*coord);
        if (it != cells->end()) visit(it->second);
      }
      continue;
    }
    // General adjacency retains historical edge IDs, unlike lattice_edges,
    // which can omit retired bonds after rebuild. Filter by bond and MVCC.
    auto follow = [&](const auto& index, bool outgoing) {
      const auto it = index.find(id);
      if (it == index.end()) return;
      for (uint32_t eid : it->second) {
        if (eid >= impl_->edges.size()) continue;
        const auto& e = impl_->edges[eid];
        if (!is_lattice_bond(e.bond_type) || !visible_edge(e, impl_->nodes, snap)) continue;
        if (outgoing && e.from == id) visit(e.to);
        if (!outgoing && e.to == id) visit(e.from);
      }
    };
    follow(impl_->out_edges, true);
    if (kind == NeighborhoodKind::Bonded) follow(impl_->in_edges, false);
  }
  std::sort(result.begin(), result.end());
  return result;
}

std::vector<Edge> GrapheneDB::incoming_edges(uint32_t node_id, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  if (snap == kInfVersion) snap = impl_->version - 1;
  std::vector<Edge> out;
  if (node_id >= impl_->nodes.size() || !visible_node(impl_->nodes[node_id], snap)) return out;
  auto it = impl_->in_edges.find(node_id);
  if (it == impl_->in_edges.end()) return out;
  out.reserve(it->second.size());
  for (uint32_t edge_id : it->second) {
    if (edge_id < impl_->edges.size() && visible_edge(impl_->edges[edge_id], impl_->nodes, snap)) {
      out.push_back(impl_->edges[edge_id]);
    }
  }
  std::sort(out.begin(), out.end(), [](const Edge& a, const Edge& b) { return a.id < b.id; });
  return out;
}

std::vector<Edge> GrapheneDB::outgoing_edges(uint32_t node_id, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  if (snap == kInfVersion) snap = impl_->version - 1;
  std::vector<Edge> out;
  if (node_id >= impl_->nodes.size() || !visible_node(impl_->nodes[node_id], snap)) return out;
  auto it = impl_->out_edges.find(node_id);
  if (it == impl_->out_edges.end()) return out;
  out.reserve(it->second.size());
  for (uint32_t edge_id : it->second) {
    if (edge_id < impl_->edges.size() && visible_edge(impl_->edges[edge_id], impl_->nodes, snap)) {
      out.push_back(impl_->edges[edge_id]);
    }
  }
  std::sort(out.begin(), out.end(), [](const Edge& a, const Edge& b) { return a.id < b.id; });
  return out;
}

std::optional<Node> GrapheneDB::get_node(uint32_t id, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  if (snap == kInfVersion) snap = impl_->version - 1;
  if (id >= impl_->nodes.size() || !visible_node(impl_->nodes[id], snap)) return std::nullopt;
  Node result = impl_->nodes[id];
  if (result.vector.empty()) {
    auto v = impl_->vector_of(result);
    result.vector.assign(v.begin(), v.end());
  }
  return result;
}

std::optional<Edge> GrapheneDB::get_edge(uint32_t id, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  if (snap == kInfVersion) snap = impl_->version - 1;
  if (id >= impl_->edges.size() || !visible_edge(impl_->edges[id], impl_->nodes, snap)) return std::nullopt;
  return impl_->edges[id];
}

std::vector<SearchResult> GrapheneDB::vector_search(const std::vector<float>& query, size_t k, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  std::string reason;
  if (!impl_->vector_valid(query, &reason) || k == 0) return {};
  uint64_t current = impl_->version - 1;
  if (snap == kInfVersion) snap = current;
  if (snap == current && impl_->vector_index) {
    return impl_->vector_index->search(query, k);
  }
  std::vector<SearchResult> scored;
  for (const auto& n : impl_->nodes) {
    if (!visible_node(n, snap)) continue;
    scored.push_back({n.id, cosine(query, impl_->vector_of(n))});
  }
  size_t kk = std::min(k, scored.size());
  std::partial_sort(scored.begin(), scored.begin() + kk, scored.end(), [](auto& a, auto& b) { return a.score > b.score; });
  scored.resize(kk);
  return scored;
}

std::vector<SearchResult> GrapheneDB::vector_search_filtered(
    const std::vector<float>& query, size_t k,
    const std::function<bool(const Node&)>& filter, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  std::string reason;
  if (!filter || !impl_->vector_valid(query, &reason) || k == 0) return {};
  const uint64_t current = impl_->version - 1;
  if (snap == kInfVersion) snap = current;
  if (snap == current && impl_->vector_index) {
    return impl_->vector_index->search_filtered(query, k, [&](uint32_t id) {
      return id < impl_->nodes.size() && visible_node(impl_->nodes[id], snap) && filter(impl_->nodes[id]);
    });
  }
  std::vector<SearchResult> scored;
  for (const auto& n : impl_->nodes)
    if (visible_node(n, snap) && filter(n)) scored.push_back({n.id, cosine(query, impl_->vector_of(n))});
  const size_t kk = std::min(k, scored.size());
  std::partial_sort(scored.begin(), scored.begin() + kk, scored.end(), [](auto& a, auto& b) {
    return a.score == b.score ? a.node_id < b.node_id : a.score > b.score;
  });
  scored.resize(kk);
  return scored;
}

MemoryBundle GrapheneDB::causal_search(const std::vector<float>& query, uint64_t query_signature, QueryMode mode, uint64_t snap) const {
  std::shared_lock lock(impl_->mu);
  MemoryBundle out;
  std::string reason;
  if (!impl_->vector_valid(query, &reason)) { out.abstain = true; out.reason = "VECTOR_DIMENSION_MISMATCH: " + reason; return out; }
  if (snap == kInfVersion) snap = impl_->version - 1;
  out.snapshot_version = snap;
  std::vector<uint32_t> candidates;
  for (const auto& kv : impl_->planes) {
    int overlap = popcount64(kv.first & query_signature);
    int required = std::max(1, popcount64(query_signature) - 1);
    if (overlap >= required) {
      for (uint32_t id : kv.second) if (id < impl_->nodes.size() && visible_node(impl_->nodes[id], snap)) candidates.push_back(id);
    }
  }
  if (candidates.size() < impl_->opt.tuning.min_candidate_floor) {
    std::vector<SearchResult> fallback;
    for (const auto& n : impl_->nodes) if (visible_node(n, snap)) fallback.push_back({n.id, cosine(query, impl_->vector_of(n))});
    std::sort(fallback.begin(), fallback.end(), [](auto& a, auto& b) { return a.score > b.score; });
    for (size_t i = 0; i < std::min<size_t>(impl_->opt.tuning.min_candidate_floor, fallback.size()); ++i) candidates.push_back(fallback[i].node_id);
  }
  std::sort(candidates.begin(), candidates.end());
  candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
  std::vector<SearchResult> anchors;
  for (uint32_t id : candidates) {
    const auto& n = impl_->nodes[id];
    double s = cosine(query, impl_->vector_of(n)) + ((n.symptom || n.impact) ? impl_->opt.tuning.symptom_or_impact_boost : 0.0);
    anchors.push_back({id, s});
  }
  std::sort(anchors.begin(), anchors.end(), [](auto& a, auto& b) { return a.score > b.score; });
  if (anchors.empty() || anchors.front().score < impl_->opt.tuning.min_anchor_score) { out.abstain = true; out.reason = "NO_STABLE_ANCHOR"; return out; }
  size_t inspect = std::min<size_t>(impl_->opt.tuning.max_anchor_inspect, anchors.size());
  std::map<uint32_t, int> incidents;
  for (size_t i = 0; i < inspect; ++i) incidents[impl_->nodes[anchors[i].node_id].incident]++;
  int max_inc = 0; for (auto& kv : incidents) max_inc = std::max(max_inc, kv.second);
  if (anchors.front().score < impl_->opt.tuning.high_confidence_anchor_score && static_cast<double>(max_inc) / inspect < impl_->opt.tuning.min_incident_concentration && mode != QueryMode::Theoretical) {
    out.abstain = true; out.reason = "AMBIGUOUS"; return out;
  }
  auto lattice_activation = impl_->propagate_lattice_activation(anchors, inspect, mode, snap);
  std::map<uint32_t, MemoryBundle> by_root;
  for (size_t i = 0; i < inspect; ++i) {
    Path p = impl_->reverse_root(anchors[i].node_id, mode, snap);
    if (p.nodes.empty()) continue;
    p.score *= anchors[i].score;
    uint32_t root = p.nodes.front();
    auto& b = by_root[root];
    b.target_node = root;
    b.paths.push_back(p);
    b.semantic_candidates.push_back(anchors[i].node_id);
    for (uint32_t nid : p.nodes) {
      auto lit = lattice_activation.find(nid);
      if (lit != lattice_activation.end()) b.lattice_score = std::max(b.lattice_score, lit->second);
    }
  }
  if (by_root.empty()) { out.abstain = true; out.reason = "NO_PATH"; return out; }
  double best_score = -1.0;
  for (auto& kv : by_root) {
    auto& b = kv.second;
    std::set<uint32_t> unique_edges;
    int contradictions = 0;
    double sum = 0.0;
    for (const auto& p : b.paths) {
      unique_edges.insert(p.edges.begin(), p.edges.end());
      contradictions += p.contains_contradiction ? 1 : 0;
      sum += p.score;
    }
    b.degeneracy = static_cast<double>(b.paths.size());
    b.diversity = b.paths.empty() ? 0.0 : static_cast<double>(unique_edges.size()) / std::max<size_t>(1, b.paths.size());
    b.contradiction = b.paths.empty() ? 0.0 : static_cast<double>(contradictions) / b.paths.size();
    b.confidence = 0.35 * std::min(1.0, b.degeneracy / 3.0) + 0.25 * std::min(1.0, b.diversity / 4.0) - 0.25 * b.contradiction + sum / std::max<size_t>(1, b.paths.size());
    if (impl_->opt.tuning.enable_lattice_retrieval && b.lattice_score > 0.0) {
      b.confidence += impl_->opt.tuning.lattice_weight * std::min(1.0, b.lattice_score);
      std::set<uint32_t> seen_neighbors;
      for (const auto& p : b.paths) {
        for (uint32_t nid : p.nodes) {
          auto it = lattice_activation.find(nid);
          if (it != lattice_activation.end() && seen_neighbors.insert(nid).second) b.lattice_neighbors.push_back(nid);
        }
      }
      b.lattice_explanation.push_back("activation propagated through graphene-inspired lattice bonds");
    }
    if (b.confidence > best_score) { best_score = b.confidence; out = b; }
  }
  out.confidence = std::clamp(out.confidence, 0.0, 1.0);
  out.snapshot_version = snap;
  if (out.confidence < impl_->opt.tuning.min_bundle_confidence && mode != QueryMode::Theoretical) { out.abstain = true; out.reason = "LOW_STABILITY"; }
  if (!out.abstain) {
    out.why_retrieved.push_back("semantic similarity to candidate memories");
    out.why_retrieved.push_back("signature-plane candidate reduction");
    out.why_retrieved.push_back("causal path from root memory to anchor memory");
    if (out.lattice_score > 0.0) out.why_retrieved.push_back("lattice propagation through graphene-inspired neighbor bonds");
    if (out.contradiction > 0.0) out.why_retrieved.push_back("contains contradiction path; confidence reduced");
  }
  return out;
}

Status GrapheneDB::compact() {
  std::unique_lock lock(impl_->mu);
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
  return impl_->checkpoint_unlocked();
}

Status GrapheneDB::backup(const fs::path& destination_dir) const {
  std::shared_lock lock(impl_->mu);
  if (!impl_->open) return Status::error(ErrorCode::NotOpen, "database is not open");
  std::error_code ec;
  fs::create_directories(destination_dir, ec);
  if (ec) return Status::error(ErrorCode::IoError, "cannot create backup dir: " + ec.message());
  for (const auto& src : {impl_->data_path, impl_->wal_path, impl_->manifest_path, impl_->physical_lattice_path, impl_->physical_lattice_bin_path, impl_->nodeidx_path}) {
    if (env_enabled("GRAPHENEDB_TEST_FAIL_BACKUP_COPY")) {
      return Status::error(ErrorCode::IoError, "injected backup copy failure");
    }
    if (fs::exists(src)) fs::copy_file(src, destination_dir / src.filename(), fs::copy_options::overwrite_existing, ec);
    if (ec) return Status::error(ErrorCode::IoError, "backup failed: " + ec.message());
  }
  return Status::ok();
}

Status GrapheneDB::inspect(std::string* out) const {
  std::shared_lock lock(impl_->mu);
  if (!out) return Status::error(ErrorCode::InvalidInput, "out cannot be null");
  auto os = classic<std::ostringstream>();
  uint64_t snap = impl_->version - 1;
  os << "GrapheneDB v1\n";
  os << "path=" << impl_->dir.string() << "\n";
  os << "manifest_format=" << kManifestFormatVersion << "\n";
  os << "storage_format=" << kStorageFormatVersion << "\n";
  os << "wal_frame_format=" << kWalFrameFormatVersion << "\n";
  os << "lattice_format=" << kLatticeFormatVersion << "\n";
  os << "extraction_format=" << kExtractionFormatVersion << "\n";
  os << "dimension=" << impl_->opt.dimension << "\n";
  os << "version=" << snap << "\n";
  os << "nodes_visible=" << impl_->live_node_count << "\n";
  os << "edges_visible=" << impl_->live_edge_count << "\n";
  std::error_code ec;
  uint64_t wal_bytes = fs::exists(impl_->wal_path, ec) ? fs::file_size(impl_->wal_path, ec) : 0;
  if (ec) wal_bytes = 0;
  ec.clear();
  uint64_t data_bytes = fs::exists(impl_->data_path, ec) ? fs::file_size(impl_->data_path, ec) : 0;
  if (ec) data_bytes = 0;
  os << "wal_rotate_bytes=" << impl_->opt.wal_rotate_bytes << "\n";
  os << "wal_bytes=" << wal_bytes << "\n";
  os << "data_bytes=" << data_bytes << "\n";
  os << "vector_index_requested=" << vector_index_kind_name(impl_->opt.vector_index_kind) << "\n";
  os << "vector_index=" << (impl_->vector_index ? impl_->vector_index->name() : "none") << "\n";
  if (impl_->resolve_vector_index_kind() == VectorIndexKind::Faiss) {
    os << "faiss_m=" << impl_->opt.faiss_m << "\n";
    os << "faiss_ef_construction=" << impl_->opt.faiss_ef_construction << "\n";
    os << "faiss_ef_search=" << impl_->opt.faiss_ef_search << "\n";
    os << "faiss_exact_threshold=" << impl_->opt.faiss_exact_threshold << "\n";
    os << "vector_index_cache=" << (impl_->vector_cache_restored ? "restored" : "none") << "\n";
  }
#ifdef GRAPHENEDB_HNSW_SWEEP
  if (auto* graph = dynamic_cast<FaissVectorIndex*>(impl_->vector_index.get())) {
    os << "faiss_buffered=" << graph->benchmark_buffered() << "\n";
    os << "faiss_slots=" << graph->benchmark_graph_size() << "\n";
  }
#endif
  os << "maintenance_required=" << (impl_->maintenance_warning.empty() ? "false" : "true") << "\n";
  os << "maintenance_warning=" << impl_->maintenance_warning << "\n";
  os << "planes=" << impl_->planes.size() << "\n";
  os << "lattice_required=" << (impl_->opt.require_lattice ? "true" : "false") << "\n";
  os << "lattice_retrieval=" << (impl_->opt.tuning.enable_lattice_retrieval ? "true" : "false") << "\n";
  os << "physical_lattice_storage=" << (impl_->opt.physical_lattice_storage ? "true" : "false") << "\n";
  os << "physical_lattice_primary=" << (impl_->opt.physical_lattice_primary ? "true" : "false") << "\n";
  os << "physical_lattice_radius=" << impl_->opt.physical_lattice_radius << "\n";
  std::error_code lec;
  uint64_t lattice_bytes = fs::exists(impl_->physical_lattice_path, lec) ? fs::file_size(impl_->physical_lattice_path, lec) : 0;
  uint64_t lattice_bin_bytes = fs::exists(impl_->physical_lattice_bin_path, lec) ? fs::file_size(impl_->physical_lattice_bin_path, lec) : 0;
  if (lec) lattice_bytes = 0;
  os << "physical_lattice_file=" << impl_->physical_lattice_path.string() << "\n";
  os << "physical_lattice_bytes=" << lattice_bytes << "\n";
  os << "physical_lattice_bin_file=" << impl_->physical_lattice_bin_path.string() << "\n";
  os << "physical_lattice_bin_bytes=" << lattice_bin_bytes << "\n";
  os << "lattice_nodes=" << impl_->lattice_nodes.size() << "\n";
  os << "dense_lattice_cells=" << impl_->dense_lattice_cells.size() << "\n";
  os << "dense_lattice_index=" << (impl_->dense_lattice_enabled() ? "true" : "false") << "\n";
  size_t lattice_edge_count = 0;
  for (const auto& kv : impl_->lattice_edges) lattice_edge_count += kv.second.size();
  os << "lattice_edge_refs=" << lattice_edge_count << "\n";
  *out = os.str();
  return Status::ok();
}

Status GrapheneDB::validate(std::string* report) const {
  std::shared_lock lock(impl_->mu);
  auto os = classic<std::ostringstream>();
  bool ok = true;
  if (impl_->opt.dimension == 0) { ok = false; os << "FAIL dimension zero\n"; }
  for (const auto& n : impl_->nodes) {
    if (n.created_version == kInfVersion) continue;
    if (impl_->vector_of(n).size() != impl_->opt.dimension) { ok = false; os << "FAIL node " << n.id << " dimension mismatch\n"; }
    for (float f : impl_->vector_of(n)) if (!std::isfinite(f)) { ok = false; os << "FAIL node " << n.id << " non-finite vector\n"; }
    if (impl_->opt.require_lattice && visible_node(n, impl_->version - 1) && !n.lattice) { ok = false; os << "FAIL node " << n.id << " missing lattice coordinate\n"; }
  }
  std::unordered_map<LatticeCoord, uint32_t, Impl::LatticeCoordHash> coords;
  for (const auto& n : impl_->nodes) {
    if (n.created_version == kInfVersion || !visible_node(n, impl_->version - 1) || !n.lattice) continue;
    auto inserted = coords.emplace(*n.lattice, n.id);
    if (!inserted.second) { ok = false; os << "FAIL duplicate lattice coordinate on nodes " << inserted.first->second << " and " << n.id << "\n"; }
  }
  if (impl_->opt.physical_lattice_storage) {
    if (impl_->opt.physical_lattice_primary) {
      if (!fs::exists(impl_->physical_lattice_bin_path)) {
        ok = false; os << "FAIL physical lattice binary file missing\n";
      } else {
        std::ifstream bin(impl_->physical_lattice_bin_path, std::ios::binary);
        Impl::PhysicalLatticeHeader header{};
        bin.read(reinterpret_cast<char*>(&header), sizeof(header));
        if (!bin || std::string(header.magic, header.magic + 6) != "GDBHEX") {
          ok = false; os << "FAIL physical lattice binary header corrupt\n";
        } else {
          if (header.visible_cells != coords.size()) {
            ok = false; os << "FAIL physical lattice binary visible cells " << header.visible_cells << " != lattice node count " << coords.size() << "\n";
          }
          for (const auto& kv : coords) {
            uint64_t absolute = 0;
            auto ost = impl_->physical_absolute_ordinal_unlocked(kv.first, &absolute);
            if (!ost) { ok = false; os << "FAIL physical lattice coord outside radius for node " << kv.second << "\n"; continue; }
            Impl::PhysicalCellRecord rec{};
            bin.clear();
            bin.seekg(static_cast<std::streamoff>(sizeof(Impl::PhysicalLatticeHeader) + absolute * sizeof(Impl::PhysicalCellRecord)));
            bin.read(reinterpret_cast<char*>(&rec), sizeof(rec));
            if (!bin || rec.node_id != kv.second) {
              ok = false; os << "FAIL physical lattice binary cell mismatch for node " << kv.second << "\n";
              break;
            }
            uint32_t crc = rec.checksum; rec.checksum = 0;
            if (crc != Impl::fnv32_cell(rec)) { ok = false; os << "FAIL physical lattice binary checksum for node " << kv.second << "\n"; break; }
          }
        }
      }
      if (!fs::exists(impl_->nodeidx_path)) { ok = false; os << "FAIL nodeidx file missing\n"; }
    } else if (!fs::exists(impl_->physical_lattice_path)) {
      ok = false; os << "FAIL physical lattice file missing\n";
    } else {
      std::ifstream lin(impl_->physical_lattice_path, std::ios::binary);
      std::string line;
      size_t cell_count = 0;
      while (std::getline(lin, line)) {
        if (!lin.eof() && !line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::string_view payload;
        if (!parse_frame_line(line, &payload)) { ok = false; os << "FAIL physical lattice corrupt frame\n"; break; }
        if (payload.rfind("CELL\t", 0) == 0) ++cell_count;
      }
      if (cell_count != coords.size()) {
        ok = false; os << "FAIL physical lattice cell count " << cell_count << " != lattice node count " << coords.size() << "\n";
      }
    }
  }
  for (const auto& e : impl_->edges) {
    if (e.created_version == kInfVersion) continue;
    if (e.from >= impl_->nodes.size() || e.to >= impl_->nodes.size()) { ok = false; os << "FAIL edge " << e.id << " missing endpoint\n"; }
    if (!visible_edge(e, impl_->nodes, impl_->version - 1) || !is_lattice_bond(e.bond_type)) continue;
    if (!std::isfinite(e.bond_strength) || e.bond_strength < 0.0 || e.bond_strength > 1.0) { ok = false; os << "FAIL edge " << e.id << " invalid bond strength\n"; }
    if (e.from >= impl_->nodes.size() || e.to >= impl_->nodes.size() || !impl_->nodes[e.from].lattice || !impl_->nodes[e.to].lattice) {
      ok = false; os << "FAIL edge " << e.id << " lattice bond missing endpoint coordinate\n"; continue;
    }
    if ((e.bond_type == BondType::Sigma || e.bond_type == BondType::Pi) && !are_same_layer_hex_neighbors(*impl_->nodes[e.from].lattice, *impl_->nodes[e.to].lattice)) {
      ok = false; os << "FAIL edge " << e.id << " invalid same-layer lattice bond\n";
    }
    if (e.bond_type == BondType::VanDerWaals && !are_cross_layer_neighbors(*impl_->nodes[e.from].lattice, *impl_->nodes[e.to].lattice, e.layer_coupling)) {
      ok = false; os << "FAIL edge " << e.id << " invalid cross-layer lattice bond\n";
    }
  }
  if (ok) os << "OK\n";
  if (report) *report = os.str();
  return ok ? Status::ok() : Status::error(ErrorCode::DataCorrupt, "validation failed");
}

} // namespace graphene
