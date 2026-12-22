#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_discovery.hpp"
#include <array>

namespace graphene {
struct ChallengeRequest {
  std::array<DiscoveryRequest,3> worlds;  // training, replication, held-out
  // Explicit negation mapping supplied by the host. Absence stays unknown.
  std::map<std::string,std::string> negatives;
};
enum class Property { Symmetric, Transitive };
enum class Verdict { Supported, Unresolved, Refuted };
struct Trial {
  uint32_t from{}, to{};
  std::vector<uint32_t> premises;
  std::optional<uint32_t> confirmation, opposition;
  bool operator==(const Trial&) const = default;
};
struct Candidate {
  std::string predicate;
  Property property{};
  std::array<std::vector<Trial>,3> trials;
  Verdict verdict{Verdict::Unresolved};
  bool operator==(const Candidate&) const = default;
};
struct ChallengeBatch {
  DiscoveryState state{DiscoveryState::Invalid};
  uint64_t snapshot{};
  std::array<uint32_t,3> schemas{};
  std::vector<Candidate> candidates;
};
}  // namespace graphene
#endif
