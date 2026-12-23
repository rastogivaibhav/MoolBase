#include "ontology_domains.hpp"
#include "graphene/ontology_paths.hpp"

using namespace domains;
using Paths = ConditionalPaths;

static void score(GrapheneDB& db,const World& w,PathRequest q,size_t baseline) {
  const auto snap = db.snapshot();
  auto short_run = Paths::predict(db,q);
  require(short_run && short_run->predictions.size() == baseline,"two-hop baseline drift");
  q.hops = 11;
  auto result = Paths::predict(db,q);
  require(result && Paths::replay(db,q,*result) && snap == db.snapshot(),"replay or write");
  int dist[12][12];
  for (size_t i = 0; i < 12; ++i) for (size_t j = 0; j < 12; ++j)
    dist[i][j] = w.direct.count({i,j}) ? 1 : 100;
  for (int k = 0; k < 12; ++k) for (int i = 0; i < 12; ++i) for (int j = 0; j < 12; ++j)
    dist[i][j] = std::min(dist[i][j],dist[i][k]+dist[k][j]);
  Links found = w.direct;
  Pair deny{};
  for (const auto& t : result->predictions) {
    Pair pair{w.index.at(t.from),w.index.at(t.to)};
    require(found.insert(pair).second && pair.first != pair.second &&
            t.premises.size() == static_cast<size_t>(dist[pair.first][pair.second]),"bad path");
    auto current = t.from;
    for (auto id : t.premises) {
      auto e = db.get_edge(id);
      require(e && e->from == current && e->metadata.at("relation_id") == "r","broken chain");
      current = e->to;
    }
    require(current == t.to,"wrong endpoint");
    if (t.premises.size() > 2) deny = pair;
  }
  require(found == w.truth && deny.first != deny.second,"coverage mismatch");
  std::cout << w.name << " two=" << baseline << " extended=" << result->predictions.size() << '\n';
  auto tiny = q;
  auto& target = tiny.fresh ? *tiny.fresh : tiny.challenge.worlds.back();
  target.max_results = 1;
  require(!Paths::predict(db,tiny),"partial result");
  target.max_results = 256;
  target.max_checks = 1;
  require(!Paths::predict(db,tiny),"check budget");
  auto forged = *result;
  forged.predictions.front().premises.clear();
  require(!Paths::replay(db,q,forged),"forged path");
  auto copy = w;
  ingest(db,copy,{deny},"no");
  require(!Paths::predict(db,q) && !Paths::replay(db,q,*result),"long denial ignored");
  q.hops = 2;
  auto unaffected = Paths::predict(db,q);
  require(unaffected && !unaffected->predictions.empty(),"missing short witness");
  const auto removed = unaffected->predictions.front().from;
  check(db.delete_node(removed));
  require(!Paths::replay(db,q,*unaffected),"retired path still replayed");
  auto after = Paths::predict(db,q);
  if (after) for (const auto& t : after->predictions)
    require(t.from != removed && t.to != removed,"retired endpoint predicted");
  check(OntologyRegistry::publish(db,w.name,1,"replacement",schema));
  require(!Paths::predict(db,q),"superseded schema");
}

int main(int argc,char** argv) {
  require(argc == 3,"fixture paths required");
  std::ifstream in(argv[1]), history(argv[2]);
  std::array<World,3> worlds{read(in),read(in),read(in)};
  read(history);
  read(history);
  auto fresh = read(history);
  fresh.name = "fourth";
  auto root = fs::temp_directory_path() /
      ("paths-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  require(fs::create_directory(root),"temporary directory collision");
  DBOptions opts;
  opts.dimension = 8;
  GrapheneDB db;
  for (size_t k = 0; k < 4; ++k) {
    auto path = root/std::to_string(k);
    check(db.open(path,opts));
    auto fold = worlds;
    PathRequest q;
    q.predicate = "r";
    q.challenge.negatives = {{"r","no"}};
    for (size_t i = 0; i < 3; ++i) {
      auto& w = fold[(k+i+1)%3];
      q.challenge.worlds[i] = {w.name,1,instant};
      check(OntologyRegistry::publish(db,w.name,0,"fixture",schema));
      ingest(db,w,k < 3 && i == 2 ? w.direct : w.truth);
    }
    if (k < 3) {
      score(db,fold[k],q,k == 0 ? 12 : 10);
    } else {
      check(OntologyRegistry::publish(db,fresh.name,0,"fixture",schema));
      ingest(db,fresh,fresh.direct);
      q.fresh = DiscoveryRequest{fresh.name,1,instant};
      require(!Paths::predict(db,q),"unretained forecast");
      check(db.start_ontology({q.challenge,true},20,5));
      auto memory = wait(db)->memory_node;
      require(memory.has_value(),"missing witness");
      check(db.close());
      check(db.open(path,opts));
      score(db,fresh,q,15);
    }
    check(db.close());
  }
  fs::remove_all(root);
}
