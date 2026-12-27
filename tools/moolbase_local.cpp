// Private subprocess protocol. The working directory is the private local home.
#include "graphene/db.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <iostream>
#include <string>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
constexpr unsigned dimension = 256;

// Stable bag of words for local keyword retrieval, without an embedding service.
std::vector<float> features(const std::string& text) {
  std::vector<float> v(dimension, 0);
  constexpr uint64_t seed = 14695981039346656037ULL;
  uint64_t hash = seed;
  for (unsigned char c : text + " ") {
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) {
      hash = (hash ^ c) * 1099511628211ULL;
    } else if (hash != seed) {
      v[hash % dimension] += 1;
      hash = seed;
    }
  }
  float norm = 0;
  for (float x : v) norm += x * x;
  if (norm == 0) v[0] = 1;
  else for (float& x : v) x /= std::sqrt(norm);
  return v;
}

// One bounded request per process, one line per result. Hex framing keeps
// arbitrary UTF-8, tabs and newlines out of the field/record separators.
using Fields = std::map<std::string, std::string>;
using graphene::GrapheneDB;
using graphene::Node;
using std::string;
using std::to_string;

Fields request() {
  Fields fields;
  string line;
  size_t total = 0;
  while (std::getline(std::cin, line)) {
    total += line.size();
    auto sep = line.find('=');
    if (total > 32768 || sep == string::npos || (line.size() - sep) % 2 == 0)
      throw std::invalid_argument("bad request");
    auto& value = fields[line.substr(0, sep)];
    for (size_t i = sep + 1; i < line.size(); i += 2)
      value += static_cast<char>(std::stoi(line.substr(i, 2), nullptr, 16));
  }
  return fields;
}

void emit(const Fields& row) {
  constexpr char hex[] = "0123456789abcdef";
  for (const auto& [key, value] : row) {
    std::cout << key << '=';
    for (unsigned char c : value) std::cout << hex[c >> 4] << hex[c & 15];
    std::cout << '\t';
  }
  std::cout << '\n';
}

string field(const Fields& fields, const string& key, const string& fallback = "") {
  auto it = fields.find(key);
  return it == fields.end() ? fallback : it->second;
}

Fields attributes(const Fields& fields) {
  Fields result;
  for (const auto& [key, value] : fields)
    if (key.starts_with("attr.")) result.emplace(key, value);
  return result;
}

bool is_root(const Node& n) {
  return n.metadata.contains("local_note");
}

string collection(const Node& n) {
  return field(n.metadata, "collection", "notes");
}

Fields memory(const Node& n) {
  Fields row = attributes(n.metadata);
  row["id"] = field(n.metadata, "revision_of", to_string(n.id));
  row["revision"] = field(n.metadata, "revision", "1");
  row["content"] = n.content;
  row["collection"] = collection(n);
  row["version"] = to_string(n.created_version);
  return row;
}

std::vector<uint32_t> versions(GrapheneDB& db, uint32_t id) {
  auto ids = db.metadata_search("revision_of", to_string(id));
  ids.push_back(id);
  std::sort(ids.begin(), ids.end());
  return ids;
}

int store(GrapheneDB& db, const string& text, Fields metadata, uint32_t& id) {
  graphene::NodeInput input;
  input.content = text;
  input.vector = features(text);
  input.metadata = std::move(metadata);
  return db.put_node(input, &id) ? 0 : 3;
}

int remember(GrapheneDB& db, const Fields& req) {
  const auto& text = req.at("text");
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ULL;
  auto key = to_string(hash);
  auto attrs = attributes(req);
  for (auto id : db.metadata_search("local_note", key)) {
    auto n = db.get_node(id);
    if (n && n->content == text && collection(*n) == req.at("collection") &&
        attributes(n->metadata) == attrs) {
      emit({{"id", to_string(id)}, {"revision", to_string(versions(db, id).size())}, {"replayed", "1"}});
      return 0;
    }
  }
  attrs["collection"] = req.at("collection");
  attrs["local_note"] = key;
  uint32_t id = 0;
  if (store(db, text, attrs, id)) return 3;
  emit({{"id", to_string(id)}, {"revision", "1"}, {"replayed", "0"}});
  return 0;
}

// Revisions are immutable nodes. Validate the base revision under the same
// exclusive database open as the append so concurrent editors cannot overwrite.
int revise(GrapheneDB& db, const Fields& req, const Node& root) {
  auto ids = versions(db, root.id);
  auto base = std::stoul(req.at("expected"));
  if (!base || base > ids.size()) return 5;
  auto previous = db.get_node(ids[base - 1]).value();
  auto attrs = req.contains("replace") ? attributes(req) : attributes(previous.metadata);
  string text = field(req, "text", previous.content);
  if (base < ids.size()) {
    auto next = db.get_node(ids[base]).value();
    if (next.content != text || attributes(next.metadata) != attrs) return 5;
    emit({{"id", to_string(root.id)}, {"revision", to_string(base + 1)}, {"replayed", "1"}});
    return 0;
  }
  attrs["collection"] = collection(root);
  attrs["revision_of"] = to_string(root.id);
  attrs["revision"] = to_string(base + 1);
  uint32_t id = 0;
  if (store(db, text, attrs, id)) return 3;
  emit({{"id", to_string(root.id)}, {"revision", to_string(base + 1)}, {"replayed", "0"}});
  return 0;
}

int link(GrapheneDB& db, const Fields& req, uint32_t from) {
  static const std::map<string, graphene::EdgeRole> roles{
    {"supports", graphene::EdgeRole::Supports}, {"contradicts", graphene::EdgeRole::Contradicts},
    {"supersedes", graphene::EdgeRole::Supersedes}, {"analogous", graphene::EdgeRole::Analogical}};
  const auto& label = req.at("relation");
  auto target = db.get_node(std::stoul(req.at("target")));
  if (!target || !is_root(*target) || from == target->id) return 4;
  const auto source_version = to_string(versions(db, from).size());
  const auto target_version = to_string(versions(db, target->id).size());
  for (auto& e : db.outgoing_edges(from)) {
    if (e.to == target->id && field(e.metadata, "local_relation") == label) {
      emit({{"edge_id", to_string(e.id)}, {"replayed", "1"},
            {"from_revision", field(e.metadata, "from_revision", "1")},
            {"to_revision", field(e.metadata, "to_revision", "1")}});
      return 0;
    }
  }
  graphene::EdgeInput input;
  input.from = from;
  input.to = target->id;
  input.origin = graphene::EdgeOrigin::Hypothetical;
  input.role = roles.at(label);
  input.metadata["local_relation"] = label;
  input.metadata["from_revision"] = source_version;
  input.metadata["to_revision"] = target_version;
  uint32_t id = 0;
  if (!db.put_edge(input, &id)) return 3;
  emit({{"edge_id", to_string(id)}, {"replayed", "0"},
        {"from_revision", source_version}, {"to_revision", target_version}});
  return 0;
}

int search(GrapheneDB& db, Fields req, int limit) {
  if (req.contains("view")) {
    auto ids = db.metadata_search("local_view", req.at("view"));
    if (ids.empty()) return 6;
    req = db.get_node(ids.front()).value().metadata;
  }
  const auto query = field(req, "query");
  const auto filters = attributes(req);
  const auto group = field(req, "collection");
  // Only current nodes participate in results. Grow the ranked candidate
  // window when filters reject hits, keeping ordinary queries inexpensive.
  auto match = [&](uint32_t id, double score) {
    auto n = db.get_node(id);
    if (!n || (!group.empty() && collection(*n) != group)) return;
    if (!is_root(*n) && !n->metadata.contains("revision_of")) return;
    for (const auto& [key, value] : filters)
      if (field(n->metadata, key) != value) return;
    auto row = memory(*n);
    if (versions(db, std::stoul(row.at("id"))).back() != id) return;
    if (score > 0) row["score"] = to_string(score);
    emit(row);
    --limit;
  };
  if (query.empty()) {
    for (uint32_t i = db.next_node_id(); i && limit; --i) match(i - 1, 0);
  } else {
    const auto vector = features(query);
    const size_t count = db.node_count();
    size_t seen = 0;
    while (limit && seen < count) {
      size_t k = std::min(count, std::max<size_t>(limit, seen * 2));
      auto hits = db.vector_search(vector, k);
      for (; seen < hits.size() && limit; ++seen) {
        if (hits[seen].score <= 0) return 0;
        match(hits[seen].node_id, hits[seen].score);
      }
      if (hits.size() < k) break;
    }
  }
  return 0;
}

int execute(GrapheneDB& db, const string& op, Fields req, int limit) {
  if (op == "remember") return remember(db, req);
  if (op == "recall") return search(db, req, limit);
  if (op == "save_view") {
    auto name = req.at("local_view");
    auto ids = db.metadata_search("local_view", name);
    if (!ids.empty() && db.get_node(ids.front()).value().metadata != req) return 7;
    uint32_t id = 0;
    if (ids.empty() && store(db, name, req, id)) return 3;
    emit({{"view", name}, {"replayed", ids.empty() ? "0" : "1"}});
    return 0;
  }
  if (op == "catalog") {
    std::map<string, size_t> counts;
    std::map<string, Fields> views;
    for (uint32_t i = 0, end = db.next_node_id(); i < end; ++i) {
      auto n = db.get_node(i);
      if (!n) continue;
      if (is_root(*n)) ++counts[collection(*n)];
      if (n->metadata.contains("local_view")) views[n->metadata.at("local_view")] = n->metadata;
    }
    for (const auto& [name, count] : counts) {
      if (!limit) break;
      emit({{"collection", name}, {"count", to_string(count)}});
      --limit;
    }
    for (const auto& [name, view] : views) {
      if (!limit) break;
      emit(view);
      --limit;
    }
    return 0;
  }
  auto root = db.get_node(std::stoul(req.at("id")));
  if (!root || !is_root(*root)) return 4;
  if (op == "link") return link(db, req, root->id);
  if (op == "revise") return revise(db, req, *root);
  auto ids = versions(db, root->id);
  if (op == "history") {
    for (auto it = ids.rbegin(); it != ids.rend() && limit; ++it, --limit)
      emit(memory(db.get_node(*it).value()));
    return 0;
  }
  if (op != "get") return 1;
  emit(memory(db.get_node(ids.back()).value()));
  for (const auto& edges : {db.outgoing_edges(root->id), db.incoming_edges(root->id)}) {
    for (const auto& e : edges) {
      if (!e.metadata.contains("local_relation")) continue;
      if (!limit) return 0;
      const auto source = field(e.metadata, "from_revision", "1");
      const auto target = field(e.metadata, "to_revision", "1");
      const bool changed = source != to_string(versions(db, e.from).size()) ||
                           target != to_string(versions(db, e.to).size());
      emit({{"edge_id", to_string(e.id)}, {"from_id", to_string(e.from)}, {"to_id", to_string(e.to)},
            {"from_revision", source}, {"to_revision", target},
            {"status", changed ? "needs_review" : "current"},
            {"relation", e.metadata.at("local_relation")}, {"origin", "hypothetical"}});
      --limit;
    }
  }
  return 0;
}
}  // namespace

int main(int argc, char** argv) try {
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
#endif
  if (argc != 3) return 1;
  int limit = std::stoi(argv[2]);
  if (limit < 1 || limit > 101) return 1;
  auto req = request();
  graphene::GrapheneDB db;
  graphene::DBOptions options;
  options.dimension = dimension;
  if (!db.open("notes", options)) return 2;
  int result = execute(db, argv[1], req, limit);
  return db.close() ? result : 3;
} catch (...) {
  return 3;
}
