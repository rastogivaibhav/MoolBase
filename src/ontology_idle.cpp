#include "graphene/ontology_idle.hpp"
#include "graphene/epistemic.hpp"

namespace graphene {
namespace {
bool bounded(const DiscoveryRequest& q) {
  Rfc3339Instant time;
  return !q.scope.empty() && q.scope.size() <= 128 && q.revision &&
      q.as_of.size() <= 64 && parse_rfc3339(q.as_of,&time) &&
      q.max_slots && q.max_slots <= 4096 && q.max_checks && q.max_checks <= 2048 &&
      q.max_results && q.max_results <= 256;
}
}  // namespace

bool OntologyJob::valid() const {
  if (auto q = std::get_if<DiscoveryRequest>(&request)) return !retain_supported && bounded(*q);
  auto q = std::get_if<ChallengeRequest>(&request);
  if (!q || q->negatives.empty() || q->negatives.size() > 32) return false;
  for (const auto& [name,no] : q->negatives)
    if (name.size() > 128 || no.size() > 128) return false;
  for (const auto& world : q->worlds)
    if (!bounded(world)) return false;
  return true;
}

std::shared_ptr<OntologyResult> OntologyJob::run(const GrapheneDB& db, uint64_t snap) const {
  auto result = std::make_shared<OntologyResult>();
  result->snapshot = snap;
  if (auto q = std::get_if<DiscoveryRequest>(&request))
    result->batch = HypoKoshEngine(db).discover_semantics(*q);
  else
    result->batch = DialecticEngine(db).challenge_properties(std::get<ChallengeRequest>(request));
  result->state = std::visit([snap](const auto& b) {
    return b.snapshot == snap ? b.state : DiscoveryState::Invalid;
  },result->batch);
  return result;
}
}  // namespace graphene
