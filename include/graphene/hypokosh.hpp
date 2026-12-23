#pragma once

#include "graphene/dialectic.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace graphene {
struct DiscoveryBatch;
struct DiscoveryRequest;

struct HypothesisProposal {
  uint32_t root_node{0};
  std::string statement;
  EdgeOrigin proposal_origin{EdgeOrigin::Hypothetical};
  double plausibility{0.0};
  std::vector<uint32_t> evidence_edges;
  std::vector<std::string> discriminating_tests;
  bool eligible_for_truth_promotion{false};
};

struct HypothesisSet {
  uint64_t snapshot_version{0};
  std::vector<HypothesisProposal> proposals;
  std::vector<std::string> discriminating_tests;
  std::vector<std::string> warnings;
  std::string epistemic_status{"abstain"};
  bool durable_writes{false};
};

class HypoKoshEngine {
 public:
  explicit HypoKoshEngine(const GrapheneDB& db);

#ifdef GRAPHENEDB_ENABLE_COGNITION
  DiscoveryBatch discover_semantics(const DiscoveryRequest&) const;
  CognitiveProposalBatch propose_compositions(const std::vector<CognitiveRule>& rules,
      size_t max_pair_checks, size_t max_candidates, size_t max_factors) const;

  CognitiveAnalogyBatch discover_analogies(const std::vector<CognitiveRule>& seeds,
      size_t max_checks) const;
  std::vector<CognitiveAbstraction> propose_abstractions(
      const std::vector<CognitiveRule>& active,
      const std::vector<CognitiveAbstraction>& existing, size_t limit) const;

#endif
  HypothesisSet propose(const std::vector<float>& query,
                        uint64_t query_signature,
                        const DialecticOptions& options = {},
                        size_t max_hypotheses = 8,
                        uint64_t snapshot_version = kInfVersion) const;

 private:
  const GrapheneDB& db_;
};

}  // namespace graphene
