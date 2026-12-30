// Native reasoning operations share the existing bounded subprocess protocol.
// ModelWorld is saved while the exclusive database open is held.
using graphene::PriorEpistemicState;
using graphene::StabilityAssessment;
using graphene::GovernedEpistemicStatus;

constexpr auto stability_fields = std::array{
    &StabilityAssessment::temporal_consistency, &StabilityAssessment::path_diversity,
    &StabilityAssessment::degeneracy_score, &StabilityAssessment::provenance_score,
    &StabilityAssessment::contradiction_score, &StabilityAssessment::pattern_lock_score,
    &StabilityAssessment::missing_evidence_penalty, &StabilityAssessment::relevance_score,
    &StabilityAssessment::target_consistency_score, &StabilityAssessment::completeness_score,
    &StabilityAssessment::independent_support_score, &StabilityAssessment::retrieval_noise_penalty,
    &StabilityAssessment::material_contradiction, &StabilityAssessment::total_score,
    &StabilityAssessment::lyapunov_energy, &StabilityAssessment::lyapunov_state_norm};

string pack_stability(const StabilityAssessment& state) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::setprecision(std::numeric_limits<double>::max_digits10);
  for (auto member : stability_fields) out << state.*member << ' ';
  return out.str();
}

bool unpack_stability(const string& value, StabilityAssessment& state) {
  std::istringstream in(value);
  in.imbue(std::locale::classic());
  for (auto member : stability_fields)
    if (!(in >> state.*member) || !std::isfinite(state.*member)) return false;
  return true;
}

bool load_prior(const graphene::ModelWorld& world, const string& scope, uint64_t snapshot,
                PriorEpistemicState& prior, uint64_t& previous_snapshot) {
  for (auto it = world.nodes().rbegin(); it != world.nodes().rend(); ++it) {
    const auto& m = it->metadata;
    if (field(m, "reasoning_scope") != scope) continue;
    previous_snapshot = std::stoull(m.at("snapshot"));
    if (previous_snapshot > snapshot) throw std::invalid_argument("reasoning state ahead of graph");
    prior.has_answer = m.at("has_answer") == "1";
    prior.operative_node = std::stoul(m.at("operative"));
    prior.committed_node = std::stoul(m.at("committed"));
    prior.last_committed_node = std::stoul(m.at("last_committed"));
    unsigned status = std::stoul(m.at("status"));
    if (status > static_cast<unsigned>(GovernedEpistemicStatus::Speculative))
      throw std::invalid_argument("bad persisted status");
    prior.status = static_cast<GovernedEpistemicStatus>(status);
    prior.bundle_hash = std::stoull(m.at("bundle"));
    if (!unpack_stability(m.at("stability"), prior.stability))
      throw std::invalid_argument("bad persisted stability");
    // Repeated reads of the same snapshot must not manufacture new dwell.
    prior.available = previous_snapshot < snapshot;
    return true;
  }
  return false;
}

string compact_text(const string& value, size_t limit = 320) {
  if (value.size() <= limit) return value;
  while (limit && (static_cast<unsigned char>(value[limit]) & 0xc0) == 0x80) --limit;
  return value.substr(0, limit) + "...";
}

int reasoning_inspect(GrapheneDB& db) {
  const auto path = std::filesystem::path(".") / "model-world.mwv";
  if (std::filesystem::is_symlink(path) || std::filesystem::is_symlink(path.string() + ".tmp")) return 3;
  graphene::ModelWorld world;
  if (std::filesystem::exists(path) &&
      (std::filesystem::file_size(path) > 32 * 1024 * 1024 || !world.load(path))) return 3;
  emit({{"nodes", to_string(db.node_count())}, {"edges", to_string(db.edge_count())},
        {"snapshot", to_string(db.snapshot())}, {"world_events", to_string(world.events().size())}});
  return 0;
}

int reasoning_list(GrapheneDB& db, const Fields& req, int limit) {
  if (limit > 10) return 1;
  uint64_t cursor = std::stoull(req.at("cursor"));
  const uint64_t end = db.next_node_id();
  if (cursor > end) return 1;
  const auto stop = std::min(end, cursor + 1000);
  std::vector<Fields> rows;
  while (cursor < stop && rows.size() < static_cast<size_t>(limit)) {
    auto node = db.get_node(static_cast<uint32_t>(cursor++));
    if (!node) continue;
    Fields row{{"id", to_string(node->id)}, {"kind", field(node->metadata, "kind")},
               {"claim_id", field(node->metadata, "claim_id")}, {"source_id", field(node->metadata, "source_id")},
               {"family_id", field(node->metadata, "evidence_family_id")}, {"excerpt", compact_text(node->content, 2048)},
               {"incident", to_string(node->incident)}, {"signature", to_string(node->signature)}};
    if (node->lattice) {
      row["q"] = to_string(node->lattice->q);
      row["r"] = to_string(node->lattice->r);
      row["layer"] = to_string(node->lattice->layer);
    }
    rows.push_back(std::move(row));
  }
  emit({{"next_cursor", to_string(cursor)}, {"more", cursor < end ? "1" : "0"}});
  for (const auto& row : rows) emit(row);
  return 0;
}

int reason_graph(GrapheneDB& db, const Fields& req, int limit) {
  if (supplied.empty() || limit > 8) return 1;
  const auto path = std::filesystem::path(".") / "model-world.mwv";
  if (std::filesystem::is_symlink(path) || std::filesystem::is_symlink(path.string() + ".tmp")) return 3;
  graphene::ModelWorld world;
  if (std::filesystem::exists(path) &&
      (std::filesystem::file_size(path) > 32 * 1024 * 1024 || !world.load(path))) return 3;
  if (world.nodes().size() > 8000) return 3;
  const auto before = world.events().size();
  const auto snapshot = db.snapshot();
  graphene::RuntimeOptions options;
  options.enable_opposition_research = true;
  options.dialectic.mode = graphene::QueryMode::Empirical;
  options.dialectic.max_hops = 4;
  options.dialectic.max_paths = 12;
  options.dialectic.semantic_candidates = 8;
  options.dialectic.max_visited_states = 12000;
  const auto route = db.causal_search(supplied, 0, options.dialectic.mode, snapshot);
  uint64_t signature = 0;
  if (!route.abstain) {
    const auto found = db.get_node(route.target_node, snapshot);
    if (found) signature = found->signature;
  }
  uint64_t previous_snapshot = 0;
  const string scope = req.at("scope");
  const bool resumed = load_prior(world, scope, snapshot, options.prior_epistemic_state, previous_snapshot);
  auto result = graphene::CompleteHypoKoshRuntime(db, &world).reason(supplied, signature, options, snapshot);
  const bool has_answer = result.final_convergence.has_answer;
  const bool committed = has_answer && (result.status == GovernedEpistemicStatus::Resolved ||
                                        result.status == GovernedEpistemicStatus::ProvisionallyResolved);
  graphene::ModelWorldNode checkpoint;
  checkpoint.type = graphene::ModelWorldNodeType::Decision;
  checkpoint.statement = "Persisted reasoning transition";
  checkpoint.origin = graphene::EdgeOrigin::Hypothetical;
  checkpoint.evidence_edges = result.evidence_edges;
  checkpoint.metadata = {
      {"reasoning_scope", scope}, {"snapshot", to_string(snapshot)},
      {"has_answer", has_answer ? "1" : "0"}, {"operative", to_string(has_answer ? result.primary_node : 0)},
      {"committed", to_string(committed ? result.primary_node : 0)},
      {"last_committed", to_string(committed ? result.primary_node :
          options.prior_epistemic_state.committed_node ? options.prior_epistemic_state.committed_node :
          options.prior_epistemic_state.last_committed_node)},
      {"status", to_string(static_cast<unsigned>(result.status))},
      {"bundle", to_string(result.final_bundle.immutable_hash)}, {"stability", pack_stability(result.final_stability)}};
  world.add(std::move(checkpoint), "Record scoped reasoning state");
  if (db.snapshot() != snapshot) return 3;
  if (!result.receipt.no_silent_promotion && result.status == GovernedEpistemicStatus::Resolved) return 3;
  if (!world.save(path)) return 3;
  size_t families = 0;
  for (const auto& fiber : result.final_bundle.fibers)
    if (has_answer && fiber.target_node == result.primary_node) families = fiber.independent_evidence_family_count;
  Fields summary = {
      {"type", "receipt"}, {"status", graphene::governed_status_name(result.status)},
      {"terminal_cause", result.receipt.terminal_cause}, {"has_answer", has_answer ? "1" : "0"},
      {"primary_node", to_string(result.primary_node)}, {"snapshot", to_string(snapshot)},
      {"family_count", to_string(families)}, {"sufficient_support", result.final_admissibility.sufficient_independent_support ? "1" : "0"},
      {"verification", to_string(static_cast<int>(result.final_admissibility.semantic_verification))},
      {"bundle_hash", to_string(result.final_bundle.immutable_hash)}, {"world_hash", to_string(world.event_log_hash())},
      {"world_events_before", to_string(before)}, {"world_events_after", to_string(world.events().size())},
      {"resumed", resumed ? "1" : "0"}, {"prior_applied", options.prior_epistemic_state.available ? "1" : "0"},
      {"previous_snapshot", to_string(previous_snapshot)}, {"lattice_score", to_string(route.lattice_score)},
      {"evidence_count", to_string(std::set<uint32_t>(result.evidence_edges.begin(), result.evidence_edges.end()).size())},
      {"fiber_bundle", result.receipt.fiber_bundle_built ? "1" : "0"},
      {"dwm", result.receipt.opposition_executed ? "1" : "0"},
      {"hypokosh", result.receipt.hypokosh_capability_enabled ? "1" : "0"},
      {"certificate", result.receipt.lyapunov_certificate_valid ? "1" : "0"},
      {"no_silent_promotion", result.receipt.no_silent_promotion ? "1" : "0"}};
  if (has_answer) {
    const auto target = db.get_node(result.primary_node, snapshot);
    if (target) summary["statement"] = compact_text(target->content);
  }
  emit(summary);
  std::set<uint32_t> seen;
  for (auto id : result.evidence_edges) {
    if (!seen.insert(id).second) continue;
    const auto edge = db.get_edge(id, snapshot);
    if (!edge) continue;
    auto node = db.get_node(edge->to, snapshot);
    if (!node) continue;
    emit({{"type", "evidence"}, {"edge_id", to_string(id)}, {"from_id", to_string(edge->from)},
          {"to_id", to_string(edge->to)}, {"origin", to_string(static_cast<unsigned>(edge->origin))},
          {"role", to_string(static_cast<unsigned>(edge->role))},
          {"source", field(edge->metadata, "source_id")}, {"family", field(edge->metadata, "evidence_family_id")},
          {"excerpt", compact_text(node->content)}});
    if (--limit == 0) break;
  }
  return 0;
}

int ingest_claim(GrapheneDB& db, const Fields& req) {
  if (supplied.empty()) return 1;
  unsigned count = std::stoul(req.at("count"));
  if (count == 0 || count > 16) return 1;
  graphene::ExtractionInput input;
  input.source_id = req.at("claim_id");
  input.signature = std::stoull(req.at("signature"));
  input.incident = std::stoul(req.at("incident"));
  graphene::ExtractionNode claim;
  claim.external_id = "claim";
  claim.content = req.at("claim");
  claim.vector = supplied;
  claim.role = graphene::ExtractionRole::Root;
  claim.metadata = {{"kind", "claim"}, {"claim_id", input.source_id}};
  input.nodes.push_back(claim);
  for (unsigned i = 0; i < count; ++i) {
    auto prefix = to_string(i) + ".";
    graphene::ExtractionNode witness;
    witness.external_id = req.at(prefix + "id");
    witness.content = req.at(prefix + "quote");
    witness.vector = parse_embedding(req.at(prefix + "vector"));
    witness.metadata = {{"kind", "claim_witness"}, {"source_id", req.at(prefix + "source")},
                        {"evidence_family_id", req.at(prefix + "family")},
                        {"source_sha256", req.at(prefix + "hash")}, {"derived_from", req.at(prefix + "lineage")},
                        {"quote_verified", "1"}};
    input.nodes.push_back(witness);
    graphene::ExtractionRelation relation;
    relation.from_external_id = claim.external_id;
    relation.to_external_id = witness.external_id;
    relation.origin = graphene::EdgeOrigin::Hypothetical;
    relation.bond_type = graphene::BondType::Synthetic;
    relation.layer_coupling = graphene::LayerCoupling::None;
    relation.role = req.at(prefix + "relation") == "contradicts" ?
        graphene::EdgeRole::Contradicts : graphene::EdgeRole::Supports;
    relation.evidence_text = witness.content;
    relation.evidence_id = witness.external_id;
    relation.metadata = witness.metadata;
    input.relations.push_back(relation);
  }
  graphene::ExtractionResult result;
  const auto status = db.put_extraction(input, &result);
  if (!status) {
    std::cerr << "Claim extraction rejected: " << status.message << '\n';
    return 3;
  }
  emit({{"id", to_string(result.external_to_node_id.at("claim"))},
        {"nodes_inserted", to_string(result.inserted_node_ids.size())},
        {"edges_inserted", to_string(result.inserted_edge_ids.size())}});
  return 0;
}
