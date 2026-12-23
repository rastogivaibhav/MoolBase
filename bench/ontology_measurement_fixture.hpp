#pragma once
#include "ontology_probe_fixture.hpp"

namespace domains {
inline const std::string readings_schema =
    "class entity\nclass sample\nrelation point entity sample direct\nrelation window entity sample direct";

struct MeasurementFixture : ProbeFixture {
  explicit MeasurementFixture(const char* file) : ProbeFixture(file,2) {
    q.answers.scope = "measurements";
  }

  void open_scope(GrapheneDB& db) {
    seed(db);
    check(OntologyRegistry::publish(db,q.answers.scope,0,"sensor",readings_schema));
  }

  GenericIngestResult load(GrapheneDB& db,int cutoff,int exception = -1,
                           std::string source = "sensor-A", std::string until = {}) const {
    auto schema_node = OntologyRegistry::load(db,"locomo",db.snapshot())->node;
    std::vector<StrictRelationRecord> rows;
    for (auto [node,i] : worlds[target].index) {
      auto entity = SemanticProbe::endpoint(schema_node,node);
      auto position = static_cast<int>(i);
      auto low = position-(position == exception ? 1 : cutoff);
      auto interval = std::to_string(low)+","+std::to_string(position-1);
      for (bool window : {false,true}) {
        GenericRelationRecord f{"p2",window ? "window" : "point",
            window ? interval : std::to_string(position),"entity","sample",source};
        f.valid_until = until;
        rows.push_back({f,entity,(window ? "w" : "x")+std::to_string(i)});
      }
    }
    GenericIngestResult out;
    check(OntologyRegistry::ingest(db,q.answers.scope,1,rows,&out));
    return out;
  }

  bool truth(const Trial& t,size_t cutoff) const {
    auto [a,b] = pair(t);
    require(a > b && a-b >= 2,"unexpected relation");
    return a-b <= cutoff;
  }
};

inline std::shared_ptr<const ProbeResult> measured(GrapheneDB& db) {
  using namespace std::chrono_literals;
  auto end = std::chrono::steady_clock::now()+60s;
  while (std::chrono::steady_clock::now() < end) {
    if (auto r = db.probe_result()) return r;
    require(db.cognition_status().state != CognitiveBackgroundState::Failed,"worker failed");
    std::this_thread::sleep_for(5ms);
  }
  throw std::runtime_error("measurement timeout");
}
}  // namespace domains
