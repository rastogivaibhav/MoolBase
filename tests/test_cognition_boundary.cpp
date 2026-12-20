#include "graphene/db.hpp"
#include <chrono>
#include <filesystem>
#include <stdexcept>

using namespace graphene;
namespace fs = std::filesystem;
static void check(bool ok) {
  if (!ok) throw std::runtime_error("cognitive metadata admission failed");
}

int main() {
  const auto dir = fs::temp_directory_path() / ("cognition-boundary-" +
      std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  GrapheneDB db;
  DBOptions opt;
  opt.dimension = 2;
  check(bool(db.open(dir, opt)));
  NodeInput ordinary;
  ordinary.content = "ordinary";
  ordinary.vector = {1, 0};
  ordinary.metadata["category"] = "ordinary";
  check(bool(db.put_node(ordinary)));
  auto snap = db.snapshot();
  for (auto key : {"cognition.schema", "cognition.grant", "grant.principal"}) {
    auto fake = ordinary;
    fake.metadata[key] = "untrusted";
    check(db.put_node(fake).code == ErrorCode::InvalidInput);
    BatchInput batch;
    batch.nodes = {ordinary, fake};
    check(db.put_batch(batch).code == ErrorCode::InvalidInput);
    ExtractionInput extraction;
    extraction.source_id = "demo";
    ExtractionNode node;
    node.external_id = "example";
    node.content = ordinary.content;
    node.vector = ordinary.vector;
    node.metadata = fake.metadata;
    extraction.nodes.push_back(node);
    check(db.put_extraction(extraction).code == ErrorCode::InvalidInput);
    check(db.snapshot() == snap && db.node_count() == 1);
  }
  check(bool(db.close()));
  fs::remove_all(dir);
}
