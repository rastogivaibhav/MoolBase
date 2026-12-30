// Private subprocess protocol. The working directory is the private local home.
#include "graphene/db.hpp"
#include "graphene/hypokosh_runtime.hpp"
#include <iomanip>
#include <limits>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {
constexpr unsigned default_dimension = 256;
constexpr unsigned max_dimension = 2048;
// Checkpoint once committed WAL bytes pass this, so reopening stays cheap.
constexpr uint64_t wal_rotate_bytes = 256 * 1024;
unsigned dimension = default_dimension;
// A caller-supplied embedding for this request. Empty means keyword features.
std::vector<float> supplied;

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

std::vector<float> embedding(const std::string& text) {
  return supplied.empty() ? features(text) : supplied;
}

std::vector<float> parse_embedding(const std::string& text) {
  std::vector<float> v;
  std::istringstream in(text);
  in.imbue(std::locale::classic());
  for (float x; in >> x;) {
    if (!std::isfinite(x)) throw std::invalid_argument("bad vector");
    v.push_back(x);
  }
  if (!in.eof() || v.size() != dimension) throw std::invalid_argument("bad vector");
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
    if (total > 262144 || sep == string::npos || (line.size() - sep) % 2 == 0)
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

bool unlinked(GrapheneDB& db, uint32_t edge) {
  return !db.metadata_search("local_unlink", to_string(edge)).empty();
}

int store(GrapheneDB& db, const string& text, Fields metadata, uint32_t& id) {
  graphene::NodeInput input;
  input.content = text;
  input.vector = embedding(text);
  input.metadata = std::move(metadata);
  return db.put_node(input, &id) ? 0 : 3;
}

int remember(GrapheneDB& db, const Fields& req) {
  const auto& text = req.at("text");
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ULL;
  auto key = to_string(hash);
  auto attrs = attributes(req);
  if (!req.contains("force")) {
    std::set<uint32_t> candidates;
    for (auto id : db.metadata_search("local_note", key)) candidates.insert(id);
    for (auto id : db.metadata_search("local_text", key))
      if (auto n = db.get_node(id))
        candidates.insert(std::stoul(field(n->metadata, "revision_of", to_string(id))));
    for (auto id : candidates) {
      const auto ids = versions(db, id);
      auto n = db.get_node(ids.back());
      if (n && n->content == text && collection(*n) == req.at("collection") &&
          attributes(n->metadata) == attrs) {
        emit({{"id", to_string(id)}, {"revision", to_string(ids.size())}, {"replayed", "1"}});
        return 0;
      }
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
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ULL;
  attrs["local_text"] = to_string(hash);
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
    if (e.to == target->id && field(e.metadata, "local_relation") == label && !unlinked(db, e.id)) {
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
  // Import restores the revisions a link was originally made against.
  input.metadata["from_revision"] = field(req, "from_revision", source_version);
  input.metadata["to_revision"] = field(req, "to_revision", target_version);
  uint32_t id = 0;
  if (!db.put_edge(input, &id)) return 3;
  emit({{"edge_id", to_string(id)}, {"replayed", "0"},
        {"from_revision", input.metadata["from_revision"]}, {"to_revision", input.metadata["to_revision"]}});
  return 0;
}

int unlink(GrapheneDB& db, const Fields& req, uint32_t from) {
  const auto to = std::stoul(req.at("target"));
  size_t removed = 0;
  for (auto& e : db.outgoing_edges(from)) {
    if (e.to != to || field(e.metadata, "local_relation") != req.at("relation") || unlinked(db, e.id)) continue;
    uint32_t id = 0;
    if (store(db, "unlink", {{"local_unlink", to_string(e.id)}}, id)) return 3;
    ++removed;
  }
  emit({{"removed", to_string(removed)}});
  return 0;
}

// Opening a store sets aside interrupted checkpoint files. They hold record
// text, so erasure has to remove them as well.
bool scrub_quarantine() {
  const auto quarantine = std::filesystem::path("notes") / "recovery";
  std::error_code ec;
  if (!std::filesystem::exists(quarantine, ec)) return !ec;
  std::vector<std::filesystem::path> leftovers;
  for (std::filesystem::directory_iterator it(quarantine, ec), end; !ec && it != end; it.increment(ec))
    if (it->path().filename().string().rfind("graphene.data.tmp", 0) == 0) leftovers.push_back(it->path());
  for (const auto& path : leftovers)
    if (!ec) std::filesystem::remove(path, ec);
  return !ec;
}

// Delete every revision, then checkpoint so the text leaves the WAL.
int forget(GrapheneDB& db, uint32_t id) {
  auto root = db.get_node(id);
  if (!root && id < db.next_node_id()) {
    // Already deleted. A retry after a failed checkpoint must still erase the
    // leftover records, and succeeds so the caller knows they are gone.
    if (!db.compact() || !scrub_quarantine()) return 9;
    emit({{"id", to_string(id)}, {"revisions_removed", "0"}});
    return 0;
  }
  if (!root || !is_root(*root)) return 4;
  graphene::BatchInput batch;
  batch.delete_node_ids = versions(db, id);
  const auto count = batch.delete_node_ids.size();
  if (!db.put_batch(batch)) return 3;
  if (!db.compact() || !scrub_quarantine()) return 9;
  emit({{"id", to_string(id)}, {"revisions_removed", to_string(count)}});
  return 0;
}

std::vector<std::pair<uint32_t, graphene::Edge>> live_links(GrapheneDB& db, uint32_t root) {
  std::vector<std::pair<uint32_t, graphene::Edge>> result;
  for (const auto& e : db.outgoing_edges(root))
    if (e.metadata.contains("local_relation") && !unlinked(db, e.id)) result.emplace_back(e.id, e);
  return result;
}

Fields counts(GrapheneDB& db) {
  size_t memories = 0, revisions = 0, links = 0, views = 0;
  for (uint32_t i = 0, end = db.next_node_id(); i < end; ++i) {
    auto n = db.get_node(i);
    if (!n) continue;
    if (is_root(*n)) {
      ++memories;
      ++revisions;
      links += live_links(db, i).size();
    } else if (n->metadata.contains("revision_of")) ++revisions;
    else if (n->metadata.contains("local_view")) ++views;
  }
  return {{"memories", to_string(memories)}, {"revisions", to_string(revisions)},
          {"links", to_string(links)}, {"views", to_string(views)}};
}

int check(GrapheneDB& db, bool totals) {
  Fields row = totals ? counts(db) : Fields{};
  string report;
  const bool valid = static_cast<bool>(db.validate(&report));
  row["valid"] = valid ? "1" : "0";
  row["report"] = report.substr(0, 4096);
  if (totals) {
    std::error_code ec;
    for (const auto& [key, file] : {std::pair<string, string>{"wal_bytes", "graphene.wal"},
                                    {"data_bytes", "graphene.data"}}) {
      const auto size = std::filesystem::file_size(std::filesystem::path("notes") / file, ec);
      row[key] = to_string(ec ? 0 : size);
    }
  }
  emit(row);
  return 0;
}

int export_all(GrapheneDB& db) {
  std::map<string, Fields> views;
  std::vector<Fields> links;
  for (uint32_t i = 0, end = db.next_node_id(); i < end; ++i) {
    auto n = db.get_node(i);
    if (!n) continue;
    if (n->metadata.contains("local_view")) {
      Fields row = n->metadata;
      row["type"] = "view";
      views[n->metadata.at("local_view")] = row;
    }
    if (!is_root(*n)) continue;
    for (auto id : versions(db, i)) {
      Fields row = memory(db.get_node(id).value());
      row["type"] = "memory";
      emit(row);
    }
    for (const auto& [edge, e] : live_links(db, i))
      links.push_back({{"type", "link"}, {"from_id", to_string(e.from)}, {"to_id", to_string(e.to)},
                       {"relation", e.metadata.at("local_relation")},
                       {"from_revision", field(e.metadata, "from_revision", "1")},
                       {"to_revision", field(e.metadata, "to_revision", "1")}});
  }
  for (const auto& row : links) emit(row);
  for (const auto& [name, row] : views) emit(row);
  return 0;
}

// A single mixed letter/digit code can identify an entity without a schema.
// Restrict punctuation so the JSON string value needs no escaping.
bool identifier(const string& query) {
  bool letter = false, digit = false;
  for (char c : query) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) letter = true;
    else if (c >= '0' && c <= '9') digit = true;
    else if (c != '-' && c != '_' && c != '.' && c != '/') return false;
  }
  return letter && digit;
}

// Keep term boundaries consistent with the legacy vectors, without hashing
// different words into the same feature. Views borrow only during the callback.
template<class Visit>
void words(string text, Visit visit) {
  size_t start = 0;
  text += ' ';
  for (size_t i = 0; i < text.size(); ++i) {
    unsigned char c = text[i];
    if (c >= 'A' && c <= 'Z') text[i] += 'a' - 'A';
    else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 128) continue;
    else {
      if (start < i) visit(std::string_view(text).substr(start, i - start));
      start = i + 1;
    }
  }
}

// Collect only query-term postings for the eligible corpus. No persistent
// index or rebuild is required when opening a pre-existing workspace.
struct BM25 {
  struct Posting { uint32_t id; size_t length, frequency; };
  std::map<string, std::vector<Posting>, std::less<>> terms;
  size_t documents = 0, total = 0;

  explicit BM25(const string& query) {
    words(query, [&](auto term) { terms.try_emplace(string(term)); });
  }
  void add(const Node& note) {
    ++documents;
    size_t length = 0;
    std::map<std::string_view, size_t> counts;
    words(note.content, [&](auto word) {
      ++length;
      auto it = terms.find(word);
      if (it != terms.end()) ++counts[it->first];
    });
    total += length;
    for (auto [term, count] : counts)
      terms.find(term)->second.push_back({note.id, length, count});
  }
  auto ranked(size_t window) const {
    constexpr double k = 1.2, b = 0.75;
    std::map<uint32_t, double> scores;
    for (const auto& [term, postings] : terms) {
      const double idf = std::log1p((documents - postings.size() + 0.5) / (postings.size() + 0.5));
      for (auto [id, length, tf] : postings) {
        const double norm = 1 - b + b * length * documents / total;
        scores[id] += idf * tf * (k + 1) / (tf + k * norm);
      }
    }
    std::vector<std::pair<double, uint32_t>> hits;
    for (auto [id, score] : scores) hits.emplace_back(score, id);
    window = std::min(window, hits.size());
    std::partial_sort(hits.begin(), hits.begin() + window, hits.end(), std::greater<>());
    hits.resize(window);
    return hits;
  }
};

// Traverse within the same locked read as recall. The traversal direction
// need not be the direction of the claim, so retain both endpoints.
void evidence(GrapheneDB& db, const std::vector<uint32_t>& seeds,
              const string& group, const Fields& filters) {
  constexpr size_t max_steps = 6, max_examined = 96;
  struct Visit { uint32_t id; unsigned depth; };
  std::vector<Visit> queue;
  for (auto id : seeds) queue.push_back({id, 0});
  std::set<uint32_t> seen(seeds.begin(), seeds.end());
  std::set<uint32_t> emitted;
  size_t examined = 0;
  for (size_t i = 0; i < queue.size(); ++i) {
    const auto [parent, depth] = queue[i];
    if (depth == 3) break;
    for (bool reverse : {false, true}) {
      for (const auto& e : reverse ? db.incoming_edges(parent) : db.outgoing_edges(parent)) {
        if (++examined > max_examined) return;
        const auto other = reverse ? e.from : e.to;
        const bool seed = std::find(seeds.begin(), seeds.end(), other) != seeds.end();
        if (emitted.contains(e.id) || (seen.contains(other) && !(seed && depth == 0)) ||
            !e.metadata.contains("local_relation") || unlinked(db, e.id)) continue;
        const auto ids = versions(db, other);
        if (field(e.metadata, reverse ? "from_revision" : "to_revision", "1") != to_string(ids.size()) ||
            field(e.metadata, reverse ? "to_revision" : "from_revision", "1") !=
                to_string(versions(db, parent).size())) continue;
        auto node = db.get_node(ids.back());
        if (!node || (!group.empty() && collection(*node) != group)) continue;
        if (std::any_of(filters.begin(), filters.end(), [&](const auto& attr) {
              return field(node->metadata, attr.first) != attr.second;
            })) continue;
        if (seen.insert(other).second) queue.push_back({other, depth + 1});
        Fields step{{"origin", "hypothetical"}, {"id", to_string(other)},
                    {"from_id", to_string(e.from)}, {"to_id", to_string(e.to)},
                    {"relation", e.metadata.at("local_relation")},
                    {"revision", to_string(ids.size())}, {"hop", to_string(depth + 1)}};
        if (!seed) step["content"] = node->content;
        emit(step);
        emitted.insert(e.id);
        if (emitted.size() == max_steps) return;
      }
    }
  }
}

int search(GrapheneDB& db, Fields req, int limit) {
  const bool expand = field(req, "evidence") == "1";
  // The adapter requests one extra result for the pagination cursor.
  const size_t seed_limit = std::min(2, limit - 1);
  std::vector<uint32_t> seeds;
  size_t skip = std::stoul(field(req, "offset", "0"));
  std::optional<std::vector<float>> stored;
  if (req.contains("view")) {
    auto ids = db.metadata_search("local_view", req.at("view"));
    if (ids.empty()) return 6;
    const auto view = db.get_node(ids.front()).value();
    req = view.metadata;
    // An embedded store saved the view's query vector with the view.
    if (supplied.empty() && view.metadata.contains("local_semantic")) stored = view.vector;
  }
  const auto query = field(req, "query");
  const auto filters = attributes(req);
  const auto group = field(req, "collection");
  auto finish = [&]() {
    if (!seeds.empty()) evidence(db, seeds, group, filters);
    return 0;
  };
  // Only current nodes participate in results. Grow the ranked candidate
  // window when filters reject hits, keeping ordinary queries inexpensive.
  size_t matched = 0;
  auto match = [&](uint32_t id, double score, const string& exact = "", BM25* index = nullptr) {
    auto n = db.get_node(id);
    if (!n || (!group.empty() && collection(*n) != group)) return;
    if (!is_root(*n) && !n->metadata.contains("revision_of")) return;
    if (!exact.empty() && std::none_of(n->metadata.begin(), n->metadata.end(),
        [&](const auto& entry) {
          return entry.first.starts_with("attr.") && entry.second == exact;
        })) return;
    for (const auto& [key, value] : filters)
      if (field(n->metadata, key) != value) return;
    if (versions(db, std::stoul(field(n->metadata, "revision_of", to_string(id)))).back() != id) return;
    if (index) { index->add(*n); return; }
    auto row = memory(*n);
    ++matched;
    if (skip) { --skip; return; }
    if (score > 0) row["score"] = to_string(score);
    if (expand && !query.empty() && seeds.size() < seed_limit)
      seeds.push_back(std::stoul(row.at("id")));
    emit(row);
    --limit;
  };
  if (query.empty()) {
    for (uint32_t i = db.next_node_id(); i && limit; --i) match(i - 1, 0);
  } else {
    if (identifier(query)) {
      const string exact = "\"" + query + "\"";
      for (uint32_t i = db.next_node_id(); i && limit; --i) match(i - 1, 0, exact);
      // Never fill an exact result set with unrelated keyword hits.
      if (matched) return finish();
    }
    if (!stored && supplied.empty()) {
      BM25 index(query);
      if (index.terms.empty()) return 0;
      for (uint32_t i = db.next_node_id(); i; --i) match(i - 1, 0, "", &index);
      for (auto [score, id] : index.ranked(skip + limit)) match(id, score);
      return finish();
    }
    const auto vector = stored ? *stored : embedding(query);
    const size_t count = db.node_count();
    size_t seen = 0;
    while (limit && seen < count) {
      size_t k = std::min(count, std::max<size_t>(limit, seen * 2));
      auto hits = db.vector_search(vector, k);
      for (; seen < hits.size() && limit; ++seen) {
        if (hits[seen].score <= 0) return finish();
        match(hits[seen].node_id, hits[seen].score);
      }
      if (hits.size() < k) break;
    }
  }
  return finish();
}

#include "moolbase_reasoning.inc"

int execute(GrapheneDB& db, const string& op, Fields req, int limit) {
  if (op == "reasoning_inspect") return reasoning_inspect(db);
  if (op == "reasoning_list") return reasoning_list(db, req, limit);
  if (op == "reason_graph") return reason_graph(db, req, limit);
  if (op == "ingest_claim") return ingest_claim(db, req);
  if (op == "reasoning_init") {
    emit({{"valid", "1"}, {"dimension", to_string(db.dimension())}});
    return 0;
  }
  if (op == "remember") return remember(db, req);
  if (op == "recall") return search(db, req, limit);
  if (op == "save_view") {
    auto name = req.at("local_view");
    auto ids = db.metadata_search("local_view", name);
    if (!ids.empty() && db.get_node(ids.front()).value().metadata != req) return 7;
    uint32_t id = 0;
    // With an embedder the node carries the query vector, not one for the name.
    if (ids.empty() && store(db, name, req, id)) return 3;
    emit({{"view", name}, {"replayed", ids.empty() ? "0" : "1"}});
    return 0;
  }
  if (op == "delete_view") {
    auto ids = db.metadata_search("local_view", req.at("local_view"));
    for (auto id : ids)
      if (!db.delete_node(id)) return 3;
    emit({{"view", req.at("local_view")}, {"removed", to_string(ids.size())}});
    return 0;
  }
  if (op == "export") return export_all(db);
  if (op == "validate") return check(db, false);
  if (op == "health") return check(db, true);
  if (op == "compact") return db.compact() ? 0 : 3;
  if (op == "backup") {
    const std::filesystem::path destination = std::filesystem::u8path(req.at("destination"));
    if (!db.backup(destination / "notes")) return 3;
    emit({{"destination", req.at("destination")}});
    return 0;
  }
  if (op == "forget") return forget(db, std::stoul(req.at("id")));
  if (op == "catalog") {
    std::map<string, size_t> counts;
    std::map<string, Fields> views;
    for (uint32_t i = 0, end = db.next_node_id(); i < end; ++i) {
      auto n = db.get_node(i);
      if (!n) continue;
      if (is_root(*n)) ++counts[collection(*n)];
      if (n->metadata.contains("local_view")) views[n->metadata.at("local_view")] = n->metadata;
    }
    size_t skip = std::stoul(field(req, "offset", "0"));
    for (const auto& [name, count] : counts) {
      if (skip) { --skip; continue; }
      if (!limit) break;
      emit({{"collection", name}, {"count", to_string(count)}});
      --limit;
    }
    for (const auto& [name, view] : views) {
      if (skip) { --skip; continue; }
      if (!limit) break;
      emit(view);
      --limit;
    }
    return 0;
  }
  auto root = db.get_node(std::stoul(req.at("id")));
  if (!root || !is_root(*root)) return 4;
  if (op == "link") return link(db, req, root->id);
  if (op == "unlink") return unlink(db, req, root->id);
  if (op == "revise") return revise(db, req, *root);
  auto ids = versions(db, root->id);
  if (op == "history") {
    size_t skip = std::stoul(field(req, "offset", "0"));
    for (auto it = ids.rbegin(); it != ids.rend() && limit; ++it) {
      if (skip) { --skip; continue; }
      emit(memory(db.get_node(*it).value()));
      --limit;
    }
    return 0;
  }
  if (op != "get") return 1;
  emit(memory(db.get_node(ids.back()).value()));
  for (const auto& edges : {db.outgoing_edges(root->id), db.incoming_edges(root->id)}) {
    for (const auto& e : edges) {
      if (!e.metadata.contains("local_relation") || unlinked(db, e.id)) continue;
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
  if (req.contains("dim")) {
    dimension = std::stoul(req.at("dim"));
    req.erase("dim");
    if (dimension < 2 || dimension > max_dimension) return 1;
  }
  if (req.contains("vector")) {
    supplied = parse_embedding(req.at("vector"));
    req.erase("vector");
    if (string(argv[1]) == "save_view") req["local_semantic"] = "1";
  }
  graphene::GrapheneDB db;
  graphene::DBOptions options;
  options.dimension = dimension;
  options.wal_rotate_bytes = wal_rotate_bytes;
  const string operation = argv[1];
  if (operation == "reason_graph" || operation == "ingest_claim" || operation == "reasoning_init" ||
      operation == "reasoning_inspect" || operation == "reasoning_list") {
    options.tuning.enable_lattice_retrieval = true;
    options.create_if_missing = operation == "reasoning_init";
  }
  if (!db.open("notes", options)) return 2;
  int result = execute(db, argv[1], req, limit);
  return db.close() ? result : 3;
} catch (...) {
  return 3;
}
