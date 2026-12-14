#pragma once
#include "graphene/types.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace graphene {

// Experimental, exact product algebra over caller-supplied, typed symbolic
// identifiers. All equations are conditional on the seed axioms. A symbol's
// identity includes its asset and unit; equal units alone are not a bridge.
// This API neither learns semantics from text nor asserts observed facts.
struct CognitiveSpec {
  std::string scope;
  std::string output;
  std::vector<std::string> factors;
};
struct CognitiveRule {
  uint32_t id{0};
  CognitiveSpec spec;
  std::string domain;
  bool primitive{false};
  uint32_t consumer{0};
  uint32_t producer{0};
  std::vector<uint32_t> seed_ancestors;
};
struct CognitiveCandidate {
  CognitiveSpec spec;
  uint32_t consumer{0};
  uint32_t producer{0};
};
struct CognitiveProposalBatch {
  std::vector<CognitiveCandidate> candidates;
  size_t pair_checks{0};
  bool pair_budget_exhausted{false};
  bool proposal_budget_exhausted{false};
};
struct CognitiveChallenge {
  bool accepted{false};
  std::string reason;
};
struct CognitiveOptions {
  size_t max_epochs{16};
  size_t max_records{4096};
  size_t max_pair_checks{100000};
  size_t max_new_rules{256};
  size_t max_factors{16};
};
struct CognitiveReport {
  size_t epochs{0};
  size_t pair_checks{0};
  size_t proposed{0};
  size_t challenged{0};
  size_t rejected{0};
  size_t added{0};
  size_t invalid_records{0};
  bool quiescent{false};
  std::string stop_reason;
};

} // namespace graphene
