#include "ontology_domains.hpp"
#include <cstdlib>
#ifndef PARENT_READER
#include "graphene/ontology_memory.hpp"
#endif

using namespace domains;
int main(int argc,char** argv) {
  require(argc == 3 || argc == 5,"fixtures [directory mode]");
  const bool local = argc == 3;
  const std::string mode = local ? "test" : argv[4];
  auto path = local ? fs::temp_directory_path() /
      ("ontology-memory-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))
      : fs::path(argv[3]);
  DBOptions opts;
  opts.dimension = 8;
  opts.fsync_on_commit = true;
  if (local) require(fs::create_directory(path),"temporary directory collision");
  GrapheneDB db;
  check(db.open(path,opts));
  auto records = [&] {
    return db.cognitive_record_ids("cognition.ontology_memory.v1","conditional",db.snapshot());
  };
#ifdef PARENT_READER
  auto ids = records();
  require(ids.size() == 1 && db.get_node(ids[0])->content.starts_with("conditional-v1 "),"parent read");
#else
  std::ifstream in(argv[1]), git(argv[2]);
  std::array<World,3> worlds{read(in),read(in),read(in)};
  read(git);
  read(git);
  auto target = read(git);
  target.name = "new_history";
  ChallengeRequest q;
  q.negatives = {{"r","no"}};
  for (size_t i = 0; i < 3; ++i) q.worlds[i] = {worlds[i].name,1,instant};
  DiscoveryRequest next{target.name,1,instant};
  auto forecast = [&] { return OntologyMemory::forecast(db,q,next); };
  if (mode != "read") {
    require(!db.node_count(),"fresh store required");
    for (size_t i = 0; i < 3; ++i) {
      auto& w = worlds[i];
      check(OntologyRegistry::publish(db,w.name,0,"fixture",schema));
      ingest(db,w,i == 2 ? w.direct : w.truth,"r","2026-02-01T00:00:00Z");
    }
    check(OntologyRegistry::publish(db,target.name,0,"fixture",schema));
    ingest(db,target,target.direct);
    require(!db.start_ontology({next,true}),"discovery retention accepted");
    check(db.start_ontology({q,true},20,5));
    require(!wait(db)->memory_node && records().empty() && !forecast(),"retained incomplete hypothesis");
    check(db.stop_cognition());
    auto hidden = worlds[2].truth;
    for (const auto& pair : worlds[2].direct) hidden.erase(pair);
    ingest(db,worlds[2],hidden,"r","2026-02-01T00:00:00Z");
    const auto snap = db.snapshot();
    const auto edges = db.edge_count();
    check(db.start_ontology({q},20,5));
    require(!wait(db)->memory_node && db.snapshot() == snap && !forecast(),"default wrote");
    check(db.stop_cognition());
    check(db.start_ontology({q,true},20,5));
    auto retained = wait(db);
    require(retained->memory_node && records().size() == 1 && db.snapshot() == snap+1 &&
            db.edge_count() == edges,"retention must write one node only");
    if (mode == "wal") std::_Exit(0);
    auto cycles = db.cognition_status().cycles;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    require(cycles == db.cognition_status().cycles,"not parked");
    check(db.close());
    check(db.open(path,opts));
  }
  const auto before = db.snapshot();
  auto ids = records();
  require(ids.size() == 1,"missing durable receipt");
  check(db.start_ontology({q,true},20,5));
  require(wait(db)->memory_node == ids.front() && db.snapshot() == before,"duplicate retention");
  check(db.stop_cognition());
  for (size_t i = 0; i < 12; ++i) {
    auto nodes = db.metadata_search("ontology.identity.v1",target.name+":"+std::to_string(i),before);
    require(nodes.size() == 1,"missing target");
    target.index[nodes.front()] = i;
  }
  auto answer = forecast();
  require(answer && answer->memory_node == ids.front() && answer->candidates.size() == 1 &&
          answer->snapshot == before && db.snapshot() == before,"forecast unavailable");
  auto blind = predictions(target,answer->candidates.front());
  require(blind.size() == 15,"fourth-scope coverage");
  std::cout << "fresh predictions=" << blind.size() << " hidden="
            << target.truth.size()-target.direct.size() << '\n';
  auto tiny = next;
  tiny.max_results = 1;
  require(!OntologyMemory::forecast(db,q,tiny),"partial result leaked");
  tiny = next;
  tiny.max_checks = 1;
  require(!OntologyMemory::forecast(db,q,tiny),"checks exceeded");
  auto late = next;
  late.as_of = "2027-01-01T00:00:00Z";
  require(!OntologyMemory::forecast(db,q,late),"expired witness");
  require(!OntologyMemory::forecast(db,q,q.worlds[0]),"scope leakage");
  auto wrong = q;
  wrong.negatives["r"] = "other";
  require(!OntologyMemory::forecast(db,wrong,next),"altered mapping");
  auto forged = db.get_node(ids.front());
  NodeInput spoof;
  spoof.vector.assign(8,1);
  spoof.content = forged->content;
  spoof.metadata = forged->metadata;
  require(!db.put_node(spoof),"public forgery");
  if (local) {
    // Branch independent negative controls from a clean checkpoint.
    check(db.close());
    auto clone = path;
    clone += "-control";
    for (int test = 0; test < 5; ++test) {
      require(fs::create_directory(clone),"control directory collision");
      fs::copy(path,clone,fs::copy_options::recursive);
      check(db.open(clone,opts));
      require(forecast().has_value(),"control baseline");
      if (test == 0) {
        check(OntologyRegistry::publish(db,worlds[0].name,1,"changed",schema));
      } else if (test == 1) {
        check(db.delete_node(worlds[1].index.begin()->first));
      } else if (test == 2 || test == 4) {
        // Independently deny a two-hop conclusion and a direct premise.
        require(worlds[2].direct.count({2,1}) && worlds[2].direct.count({1,0}),"missing chain");
        ingest(db,worlds[2],test == 2 ? Links{{2,0}} : Links{{1,0}},"no");
        check(db.start_ontology({q,true},20,5));
        require(!wait(db)->memory_node && records().size() == 1,"retained refutation");
        check(db.stop_cognition());
      } else {
        GenericIngestResult out;
        check(OntologyRegistry::ingest(db,target.name,1,
              {{{"0","r","1","item","item",worlds[0].name},"0","1"}},&out));
      }
      require(!forecast(),"stale or contaminated forecast");
      check(db.close());
      fs::remove_all(clone);
    }
    check(db.open(path,opts));
    ingest(db,target,{*blind.begin()},"no");
    auto opposed = forecast();
    require(opposed && opposed->candidates.at(0).verdict == Verdict::Refuted,"target opposition");
    check(db.delete_node(ids.front()));
    require(!forecast(),"deleted memory remains eligible");
  }
#endif
  check(db.close());
  if (local) fs::remove_all(path);
}
