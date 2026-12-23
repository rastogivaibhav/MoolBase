#include "graphene/ontology_memory.hpp"
#include "graphene/epistemic.hpp"
#include "ontology_evidence.hpp"

#include <sstream>

namespace graphene {
namespace {
constexpr auto key = "cognition.ontology_memory.v1";
constexpr size_t limit = 32;
constexpr size_t bytes = 32768;

// A disputed premise need not itself be a two-hop prediction. Do not retain
// or reuse a rule from such a contract, even if all its conclusions match.
bool consistent(const ChallengeRequest& q,const detail::Evidence& input) {
  using Pair = std::pair<uint32_t,uint32_t>;
  std::map<std::string,std::set<Pair>> pairs;
  for (const auto& edge : input.active)
    pairs[edge.metadata.at("relation_id")].emplace(edge.from,edge.to);
  for (const auto& [name,no] : q.negatives)
    for (const auto& pair : pairs[name])
      if (pairs[no].count(pair)) return false;
  return true;
}

// Canonical witness equality, not a digest or authority token. Only validated
// identifier tokens, RFC3339 instants and database-local IDs enter this text.
std::string encode(const ChallengeRequest& q,const ChallengeBatch& b) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << "conditional-v1 " << q.worlds.front().as_of << '\n';
  for (size_t i = 0; i < 3; ++i)
    out << q.worlds[i].scope << ' ' << q.worlds[i].revision << ' ' << b.schemas[i] << '\n';
  for (const auto& [name,no] : q.negatives) out << "map " << name << ' ' << no << '\n';
  bool supported = false;
  for (const auto& c : b.candidates) {
    if (c.verdict != Verdict::Supported) continue;
    supported = true;
    out << "rule " << c.predicate << ' ' << (c.property == Property::Symmetric ? 'S' : 'T') << '\n';
    for (const auto& trials : c.trials) {
      out << "scope\n";
      for (const auto& t : trials) {
        out << t.from << ' ' << t.to << ' ' << t.confirmation.value();
        for (auto id : t.premises) out << ' ' << id;
        out << '\n';
        if (out.tellp() > static_cast<std::streamoff>(bytes)) return out.str();
      }
    }
  }
  return supported ? out.str() : std::string{};
}

std::optional<uint32_t> find_record(const GrapheneDB& db,uint64_t snap,
    const std::vector<uint32_t>& ids,const std::string& text) {
  if (text.empty() || text.size() > bytes || ids.size() > limit) return {};
  for (auto id : ids) {
    auto node = db.get_node(id,snap);
    if (node && node->content == text) return id;
  }
  return {};
}
}  // namespace

Status OntologyMemory::retain(GrapheneDB& db,const ChallengeRequest& q,OntologyResult& result) {
  const auto& batch = std::get<ChallengeBatch>(result.batch);
  auto text = encode(q,batch);
  if (text.empty()) return Status::ok();
  for (const auto& w : q.worlds) {
    detail::Evidence active;
    if (detail::read_evidence(db,w,result.snapshot,active) != DiscoveryState::Complete ||
        !consistent(q,active)) return Status::ok();
  }
  auto ids = db.cognitive_record_ids(key,"conditional",result.snapshot,limit);
  result.memory_node = find_record(db,result.snapshot,ids,text);
  if (result.memory_node) return Status::ok();
  if (ids.size() >= limit || text.size() > bytes || db.dimension() > 4194304) {
    result.state = DiscoveryState::Exhausted;
    result.batch = ChallengeBatch{DiscoveryState::Exhausted,result.snapshot,{},{}};
    return Status::ok();
  }
  NodeInput node;
  node.content = std::move(text);
  node.vector.assign(db.dimension(),0.0f);
  node.metadata = {{key,"conditional"},{"evidence_authority","unverified_input"}};
  uint32_t id;
  // The scheduler observes the version increment and replays before serving.
  return db.put_node_at_snapshot(node,result.snapshot,&id);
}

std::optional<ConditionalForecast> OntologyMemory::forecast(const GrapheneDB& db,
    const ChallengeRequest& contract,const DiscoveryRequest& target) {
  Rfc3339Instant issued, now;
  if (contract.worlds[0].as_of.size() > 64 || target.as_of.size() > 64 ||
      !parse_rfc3339(contract.worlds[0].as_of,&issued) || !parse_rfc3339(target.as_of,&now) ||
      !valid_at(TemporalValidity{issued,{}},now) || !target.max_checks || target.max_checks > 2048 ||
      !target.max_slots || target.max_slots > 4096 || !target.max_results || target.max_results > 256)
    return {};
  for (const auto& w : contract.worlds)
    if (w.scope == target.scope || w.as_of != contract.worlds[0].as_of ||
        w.max_slots > 4096 || w.max_checks > 2048) return {};
  const auto snap = db.snapshot();
  const auto ids = db.cognitive_record_ids(key,"conditional",snap,limit);
  if (ids.empty() || ids.size() > limit) return {};
  auto q = contract;
  for (auto& w : q.worlds) w.as_of = target.as_of;
  auto replay = DialecticEngine(db).challenge_properties(q);
  if (replay.state != DiscoveryState::Complete || replay.snapshot != snap) return {};
  auto record = find_record(db,snap,ids,encode(contract,replay));
  if (!record) return {};

  // The target must agree on the vocabulary and be source-disjoint from
  // every training world, including the original held-out challenge.
  detail::Evidence evidence;
  if (detail::read_evidence(db,target,snap,evidence) != DiscoveryState::Complete ||
      !consistent(q,evidence)) return {};
  const auto original = db.get_node(replay.schemas.front(),snap);
  const auto schema = db.get_node(evidence.schema.node,snap);
  if (!original || !schema || original->content != schema->content) return {};
  std::set<std::string> sources;
  for (const auto& edge : evidence.active) sources.insert(edge.metadata.at("source_id"));
  for (const auto& w : q.worlds) {
    detail::Evidence training;
    if (detail::read_evidence(db,w,snap,training) != DiscoveryState::Complete ||
        !consistent(q,training)) return {};
    for (const auto& edge : training.active)
      if (sources.count(edge.metadata.at("source_id"))) return {};
  }
  ConditionalForecast result{*record,snap,replay.schemas,evidence.schema.node,{}};
  if (!detail::apply_supported(q,replay,evidence,target.max_checks,target.max_results,
                               result.candidates) || db.snapshot() != snap) return {};
  return result;
}
}  // namespace graphene
