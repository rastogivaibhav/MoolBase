#pragma once
#include "graphene/types.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <optional>
#include <map>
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
  bool teacher{false};
  std::string teacher_source;
};
// Scheduling utility only: these counts do not measure truth, probability,
// evidence independence or empirical confidence.
struct CognitivePriority {
  size_t downstream_outputs{0};
  size_t seed_domains{0};
  size_t seed_ancestors{0};
  size_t factor_cost{0};
};
struct CognitiveCandidate {
  CognitiveSpec spec;
  uint32_t consumer{0};
  uint32_t producer{0};
  CognitivePriority priority;
};
struct CognitiveProposalBatch {
  std::vector<CognitiveCandidate> candidates;
  size_t pair_checks{0};
  size_t eligible_proofs{0};
  bool pair_budget_exhausted{false};
  bool proposal_budget_exhausted{false};
};
struct CognitiveChallenge {
  bool accepted{false};
  std::string reason;
};
// Exact monomial comparison over the reachable acyclic seed definitions.
// A witness sets one free symbol to 2 and all other free symbols to 1.
// Exponents encode the exact outputs 2^left and 2^right without overflow.
enum class CognitiveVerdict : uint8_t { Equivalent, Refuted, Inconclusive };
struct CognitiveCounterexample {
  std::string symbol;
  uint64_t left_exponent{0};
  uint64_t right_exponent{0};
  std::vector<std::string> opponent_factors;
  bool generated_rival{false};
};
struct CognitiveSelfPlayReport {
  CognitiveVerdict verdict{CognitiveVerdict::Inconclusive};
  size_t steps{0};
  size_t rivals_tested{0};
  size_t rivals_refuted{0};
  bool budget_exhausted{false};
  std::optional<CognitiveCounterexample> first_counterexample;
  std::string reason;
};
// A computational pattern, not a cross-scope semantic assertion.
// Slots are ordered by multiplicity then by the local symbol name.
struct CognitiveAbstraction {
  uint32_t id{0};
  std::vector<uint32_t> exponents;
  uint32_t first_witness{0};
  uint32_t second_witness{0};
};
struct CognitiveBinding {
  uint32_t abstraction_id{0};
  uint32_t rule_id{0};
  std::string scope;
  std::string output;
  std::vector<std::string> symbols;
  std::vector<uint32_t> exponents;
};
// A skill is compiled from an active abstraction and a locally proven rule.
// Names are scoped and exact; no caller-supplied executable program is accepted.
using CognitiveInputs = std::map<std::string,int64_t>;
// A conditional answer for this snapshot only. No grant or skill handle.
struct CognitiveDeduction {
  uint64_t snapshot{0};
  std::optional<uint32_t> derived_rule;
  std::vector<uint32_t> seed_ancestors;
  std::vector<int64_t> values;
};
struct CognitiveSkillRequest {
  uint32_t abstraction_id{0};
  uint32_t rule_id{0};
  std::string scope;
  std::string output;
  size_t max_records{4096};
};
// Trusted host discovery of an existing skill, not an authorization grant.
enum class CognitiveSkillSelectionState : uint8_t { Unavailable, Available, Ambiguous };
struct CognitiveSkillSelection {
  uint64_t snapshot{0};
  CognitiveSkillSelectionState state{CognitiveSkillSelectionState::Unavailable};
  std::optional<CognitiveSkillRequest> request;
};
struct CognitiveSkillResult {
  uint64_t snapshot{0};
  CognitiveBinding binding;
  std::vector<int64_t> values;
  size_t plan_multiplications{0};
  uint64_t multiplications{0};
};
// Host-mediated sharing inside one trusted database. The host authenticates
// principals and exclusively owns the writable GrapheneDB handle.
struct CognitiveSharedResult {
  uint32_t grant_id{0};
  std::string principal;
  CognitiveSkillResult skill;
};
// Explicit product procedure proposed by an untrusted teacher. Source is
// host-supplied attribution, not authenticated evidence or a trust score.
struct TeacherProcedure {
  CognitiveSpec spec;
  std::string source;
};
struct TeacherProcedureReport {
  CognitiveSelfPlayReport verification;
  std::optional<uint32_t> rule_id;
  bool created{false};
};
// Unique scoped product-graph correspondence, not semantic identity.
struct CognitiveAnalogy {
  uint32_t id{0};
  std::string source_scope;
  std::string target_scope;
  std::map<std::string,std::string> mapping;
  std::vector<uint32_t> seed_ids;
};
struct CognitiveAnalogyBatch {
  std::vector<CognitiveAnalogy> unique;
  size_t checks{0};
  size_t ambiguous{0};
  size_t refuted{0};
  size_t unsupported{0};
  bool budget_exhausted{false};
};
struct CognitiveOptions {
  size_t max_epochs{16};
  size_t max_records{4096};
  size_t max_pair_checks{100000};
  size_t max_new_rules{256};
  size_t max_factors{16};
  size_t max_self_play_steps{1000000};
  bool discover_analogies{false};
  size_t max_analogy_checks{1000000};
};
struct CognitiveReport {
  uint64_t examined_snapshot{0};
  size_t epochs{0};
  size_t pair_checks{0};
  size_t proposed{0};
  size_t eligible_proofs{0};
  bool priority_scan_complete{true};
  std::optional<CognitiveCandidate> first_selected;
  size_t challenged{0};
  size_t self_play_steps{0};
  size_t reviewed_rules{0};
  size_t rivals_tested{0};
  size_t rivals_refuted{0};
  size_t self_play_refuted{0};
  size_t self_play_inconclusive{0};
  std::optional<CognitiveCounterexample> first_counterexample;
  size_t rejected{0};
  size_t added{0};
  size_t abstractions_added{0};
  size_t invalid_abstractions{0};
  size_t analogies_added{0};
  size_t invalid_analogies{0};
  size_t analogy_checks{0};
  size_t analogy_ambiguous{0};
  size_t analogy_refuted{0};
  size_t analogy_unsupported{0};
  size_t invalid_records{0};
  bool quiescent{false};
  std::string stop_reason;
};

enum class CognitiveBackgroundState : uint8_t {
  Stopped, Waiting, Learning, Quiescent, BudgetLimited, Failed
};
struct CognitiveBackgroundOptions {
  uint32_t idle_ms{100};
  uint32_t poll_ms{25};
  // Each background slice performs at most one epoch and four new writes
  // regardless of the larger synchronous limits.
  CognitiveOptions slice;
};
struct CognitiveBackgroundReport {
  CognitiveBackgroundState state{CognitiveBackgroundState::Stopped};
  uint64_t cycles{0};
  uint64_t total_added{0};
  uint64_t total_abstractions_added{0};
  uint64_t total_analogies_added{0};
  uint64_t contention_retries{0};
  // Cumulative work since the last successful start, including retries.
  uint64_t total_pair_checks{0};
  uint64_t total_self_play_steps{0};
  uint64_t total_reviewed_rules{0};
  CognitiveReport last_cycle;
  Status last_status;
};

} // namespace graphene
