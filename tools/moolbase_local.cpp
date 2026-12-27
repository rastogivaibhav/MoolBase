// Private subprocess protocol. The working directory is the private local home.
#include "graphene/db.hpp"
#include <cmath>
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

int execute(graphene::GrapheneDB& db, const std::string& op, const std::string& text, int limit) {
  if (op == "remember") {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : text) hash = (hash ^ c) * 1099511628211ULL;
    // The index narrows candidates. Only full content equality establishes replay.
    auto key = std::to_string(hash);
    auto ids = db.metadata_search("local_note", key);
    for (auto id : ids) {
      auto note = db.get_node(id);
      if (note && note->content == text) {
        std::cout << id << " 1\n";
        return 0;
      }
    }
    graphene::NodeInput input;
    input.content = text;
    input.vector = features(text);
    input.metadata["local_note"] = key;
    uint32_t id = 0;
    if (!db.put_node(input, &id)) return 3;
    std::cout << id << " 0\n";
  } else {
    constexpr char hex[] = "0123456789abcdef";
    for (auto hit : db.vector_search(features(text), limit)) {
      auto note = db.get_node(hit.node_id);
      if (!note || hit.score <= 0) continue;
      std::cout << hit.node_id << ' ' << hit.score << ' ';
      for (unsigned char c : note->content) std::cout << hex[c >> 4] << hex[c & 15];
      std::cout << '\n';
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
  std::string op = argv[1];
  int limit = std::stoi(argv[2]);
  if ((op != "remember" && op != "recall") || limit < 1 || limit > 10) return 1;
  char buffer[4097];
  std::cin.read(buffer, sizeof buffer);
  if (!std::cin.gcount() || std::cin.gcount() > 4096) return 1;
  std::string text(buffer, std::cin.gcount());
  graphene::GrapheneDB db;
  graphene::DBOptions options;
  options.dimension = dimension;
  if (!db.open("notes", options)) return 2;
  int result = execute(db, op, text, limit);
  return db.close() ? result : 3;
} catch (...) {
  return 3;
}
