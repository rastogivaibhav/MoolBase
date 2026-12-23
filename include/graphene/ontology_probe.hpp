#pragma once
#ifdef GRAPHENEDB_ENABLE_COGNITION
#include "graphene/ontology_alignment.hpp"

namespace graphene {
struct ProbeRequest {
  AlignmentRequest alignment;
  DiscoveryRequest answers;
};
enum class ProbeState { Invalid, Exhausted, NeedEvidence, Inconsistent, Selected };
struct ProbeResult {
  ProbeState state{ProbeState::Invalid};
  uint64_t snapshot{};
  OrderHypothesis hypothesis;
  uint32_t answer_schema{};
  std::vector<uint32_t> answer_edges;
  std::vector<size_t> cutoffs;
  std::optional<Trial> question;
  std::vector<Trial> positive, negative;
  bool operator==(const ProbeResult&) const = default;
};
struct AdaptiveRequest {
  ProbeRequest input;
  size_t max_questions{4};
};

class MeasurementProbe {
 public:
  static ProbeResult evaluate(const GrapheneDB&,const AdaptiveRequest&);
  static bool replay(const GrapheneDB&,const AdaptiveRequest&,const ProbeResult&);
};

class AdaptiveProbe {
 public:
  static ProbeResult evaluate(const GrapheneDB&,const AdaptiveRequest&);
  static bool replay(const GrapheneDB&,const AdaptiveRequest&,const ProbeResult&);
};

class SemanticProbe {
 public:
  static std::string endpoint(uint32_t schema,uint32_t node);
  static ProbeResult evaluate(const GrapheneDB&,const ProbeRequest&);
  static bool replay(const GrapheneDB&,const ProbeRequest&,const ProbeResult&);
};
}  // namespace graphene
#endif
