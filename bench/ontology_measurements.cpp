#include "ontology_measurement_fixture.hpp"
#include <cstdlib>
using namespace domains;

int main(int argc,char** argv) {
  require(argc == 2 || argc == 4,"fixture [path mode]");
  const bool local = argc == 2;
  const std::string mode = local ? "test" : argv[3];
  const auto root = local ? fs::temp_directory_path() /
      ("measure-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
      : fs::path(argv[2]);
  if (local) require(fs::create_directory(root),"temporary directory collision");
  GrapheneDB db;
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  size_t questions = 0, positives = 0, negatives = 0;
  for (int k = 1; k <= (local ? 11 : 1); ++k) {
    auto path = root/std::to_string(k);
    check(db.open(path,opts));
    MeasurementFixture fixture(argv[1]);
    AdaptiveRequest request{fixture.q,4};
    if (mode != "read") {
      fixture.open_scope(db);
      if (local) {
        check(db.start_measurements(request,20,5));
        auto empty = measured(db);
        require(empty->state == ProbeState::NeedEvidence && empty->question &&
                empty->positive.empty() && empty->negative.empty(),"missing measurement");
      }
      fixture.load(db,k,-1,"sensor-A","2026-02-01T00:00:00Z");
      if (mode == "wal") std::_Exit(0);
    }
    auto snap = db.snapshot();
    if (!local) check(db.start_measurements(request,20,5));
    auto result = measured(db);
    require(result->state == ProbeState::Selected && result->cutoffs.size() == 1 &&
            result->cutoffs.front() == static_cast<size_t>(k) && snap == db.snapshot() &&
            result->answer_edges.size()%2 == 0 && result->answer_edges.size() <= 8 &&
            MeasurementProbe::replay(db,request,*result),"wrong selection");
    auto cycles = db.cognition_status().cycles;
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    require(db.cognition_status().cycles == cycles,"not parked");
    check(db.close());
    check(db.open(path,opts));
    require(MeasurementProbe::replay(db,request,*result),"reopen mismatch");
    if (!local) { check(db.close()); return 0; }
    Links scored;
    std::map<uint32_t,size_t> samples;
    for (auto [id,i] : fixture.worlds[2].index) {
      const auto key = "measurements:"+SemanticProbe::endpoint(result->hypothesis.schemas.back(),id);
      auto nodes = db.metadata_search("ontology.identity.v1",key,snap);
      require(nodes.size() == 1,"missing identity");
      samples.emplace(nodes.front(),i);
    }
    for (size_t i = 0; i < result->answer_edges.size(); i += 2) {
      auto a = db.get_edge(result->answer_edges[i]), b = db.get_edge(result->answer_edges[i+1]);
      require(a && b && a->metadata.at("relation_id") == "window" &&
              b->metadata.at("relation_id") == "point" &&
              scored.emplace(samples.at(a->from),samples.at(b->from)).second,"invalid probe witness");
      ++questions;
    }
    for (auto& t : result->positive) {
      require(scored.insert(fixture.pair(t)).second && fixture.truth(t,k),"positive error");
      ++positives;
    }
    for (auto& t : result->negative) {
      require(scored.insert(fixture.pair(t)).second && !fixture.truth(t,k),"negative error");
      ++negatives;
    }
    require(scored.size() == 55,"coverage");
    auto tiny = request;
    tiny.max_questions = 1;
    require(MeasurementProbe::evaluate(db,tiny).state == ProbeState::Exhausted,"query budget");
    auto late = request;
    late.input.answers.as_of = "2027-01-01T00:00:00Z";
    for (auto& w : late.input.alignment.worlds) w.request.as_of = late.input.answers.as_of;
    require(MeasurementProbe::evaluate(db,late).state == ProbeState::NeedEvidence,"expiry");
    if (k == 1) {
      check(db.delete_node(db.get_edge(result->answer_edges.at(0))->to));
      require(MeasurementProbe::evaluate(db,request).state == ProbeState::NeedEvidence,"retirement");
    } else if (k == 2) {
      fixture.load(db,k,-1,"locomo");
      require(MeasurementProbe::evaluate(db,request).state == ProbeState::Invalid,"source leakage");
    } else if (k == 3 || k == 4) {
      auto edge = db.get_edge(result->answer_edges.at(0));
      auto identity = db.get_node(edge->from)->metadata.at("ontology.identity.v1");
      GenericIngestResult out;
      check(OntologyRegistry::ingest(db,"measurements",1,
            {{{"p2","window",k == 3 ? "0,100" : "10,9","entity","sample","sensor-B"},
              identity.substr(identity.find(':')+1),"alternative"}},&out));
      require(MeasurementProbe::evaluate(db,request).state == ProbeState::Invalid,"bad reading");
    } else {
      check(OntologyRegistry::publish(db,"measurements",1,"revision",readings_schema));
      require(MeasurementProbe::evaluate(db,request).state == ProbeState::Invalid,"stale revision");
    }
    require(!MeasurementProbe::replay(db,request,*result),"stale replay");
    check(db.close());
  }
  require(questions == 39 && positives == 363 && negatives == 203,"O13 drift");
  std::cout << "stored comparisons=" << questions << " positives=" << positives
            << " negatives=" << negatives << '\n';
  fs::remove_all(root);
}
