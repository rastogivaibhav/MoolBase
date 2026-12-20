"""Small, invented examples for evaluator plumbing. No campaign data is read."""


def synthetic_tasks():
    families = (
        "exact_symmetric_tie",
        "exact_symmetric_tie",
        "near_tie",
        "valid_persistent_history",
        "explicit_revocation",
        "explicit_supersession",
        "refutation_insufficient_replacement",
        "earned_revision",
        "dwm_latent_evidence_positive",
        "dwm_exhausted_frontier_negative",
        "earned_resolution",
        "single_step_control",
    )
    episodes = []
    for index, family in enumerate(families):
        eid = f"synthetic-{index}"
        tie = family == "exact_symmetric_tie"
        revision = family == "earned_revision"
        latent = family == "dwm_latent_evidence_positive"
        abstain = tie or family == "refutation_insufficient_replacement"
        answer = None if abstain else ("H2" if revision else "H1")
        first = dict(id=eid + "-a", step=1, kind="support", canonical_family_id="A")
        events = [first]
        if family != "single_step_control":
            second = dict(
                id=eid + "-b", step=2, kind="support", canonical_family_id="B"
            )
            if family == "explicit_revocation":
                second.update(kind="revoke", revokes=[first["id"]])
            elif family == "explicit_supersession":
                second.update(kind="supersede", supersedes=[first["id"]])
            elif family == "valid_persistent_history":
                second["depends_on"] = [first["id"]]
            events.append(second)
        hidden = [dict(id=eid + "-hidden")] if latent else []
        oracle = dict(
            expected_terminal_operative=answer,
            expected_terminal_committed=answer,
            expected_status="contested" if abstain else "resolved",
            resolution_eligible=not abstain,
            revision_required=revision,
            challenge_warranted_steps=[2] if latent else [],
            corroboration_search_warranted_steps=[2] if latent else [],
            expected_expansion_opportunity_class=(
                "NEW_ELIGIBLE_NODE_AVAILABLE" if latent else None
            ),
            latent_evidence_ids=[e["id"] for e in hidden],
        )
        if revision:
            oracle["expected_revision"] = {
                "from": "H1",
                "to": "H2",
                "replacement_earned_step": 2,
            }
        episodes.append(
            dict(
                id=eid,
                task_family=family,
                mirror_group="pair" if tie else None,
                mirror_primary=index == 0,
                runtime=dict(events=events),
                environment=dict(latent_events=hidden),
                oracle=oracle,
            )
        )
    return {"episodes": episodes}
