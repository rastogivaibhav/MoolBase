#!/usr/bin/env python3
from __future__ import annotations

from evaluate_v3_candidate import (
    CONFIGS,
    EvaluationInputError,
    evaluate,
    validate_inputs,
)
from synthetic_v3 import synthetic_tasks


def active(task, n):
    current = {}
    for e in task["runtime"]["events"]:
        if int(e["step"]) > n:
            break
        if e["kind"] in {"support", "refute", "noop"}:
            current[e["id"]] = e
        elif e["kind"] == "revoke":
            for ref in e.get("revokes", []):
                current.pop(ref, None)
        elif e["kind"] == "supersede":
            for ref in e.get("supersedes", []):
                current.pop(ref, None)
            current[e["id"]] = e
    return current


def state(task, cfg, n):
    oracle = task["oracle"]
    current = active(task, n)
    terminal = n == len(task["runtime"]["events"])
    if cfg == "G0E":
        op = commit = None
        status = "evidence_only"
        has = False
    elif cfg in {"C0", "C1"}:
        op = oracle["expected_terminal_operative"] if terminal else None
        commit = None
        status = "operative_selected" if op else "open"
        has = op is not None
    else:
        op = oracle["expected_terminal_operative"] if terminal else None
        commit = oracle["expected_terminal_committed"] if terminal else None
        status = (
            oracle["expected_status"] if terminal else ("provisional" if op else "open")
        )
        has = op is not None
    return {
        "has_answer": has,
        "operative_hypothesis": op,
        "committed_answer": commit,
        "epistemic_status": status,
        "bundle_hash": n,
        "visited_states": n,
        "truncated": False,
        "evidence_family_ids": sorted(
            {e["canonical_family_id"] for e in current.values()}
        ),
        "dependency_lineage_ids": sorted(
            {str(x) for e in current.values() for x in e.get("depends_on", [])}
        ),
        "target_ranking": [],
    }


def episode(task, cfg):
    steps = []
    oracle = task["oracle"]
    for n, event in enumerate(task["runtime"]["events"], start=1):
        terminal = n == len(task["runtime"]["events"])
        final = state(task, cfg, n)
        events = []
        rounds = []
        if cfg in {"G1", "G2"} and terminal and oracle["resolution_eligible"]:
            events.append({"type": "resolution"})
        if (
            cfg in {"G1", "G2"}
            and oracle.get("revision_required")
            and n == oracle["expected_revision"]["replacement_earned_step"]
        ):
            events.extend([{"type": "decommitment"}, {"type": "recommitment"}])
            events.append(
                {
                    "type": "revision",
                    "previous_hypothesis": oracle["expected_revision"]["from"],
                    "hypothesis": oracle["expected_revision"]["to"],
                }
            )
        if cfg == "G2" and n in set(oracle.get("challenge_warranted_steps") or []):
            events.append(
                {
                    "type": "challenge",
                    "hypothesis": (
                        oracle["expected_revision"]["from"]
                        if oracle.get("expected_revision")
                        else None
                    ),
                }
            )
            if oracle.get("expected_expansion_opportunity_class"):
                events.append({"type": "reopen"})
        if cfg == "G2" and terminal and task["task_family"].startswith("dwm_"):
            available = bool(oracle["latent_evidence_ids"])
            rr = dict(
                round_index=0,
                trigger="dwm_opposition" if available else "initial",
                dialectical_challenge_present=available,
                corroboration_search_requested=available,
                expansion_opportunity_available=available,
                expansion_opportunity_class=oracle[
                    "expected_expansion_opportunity_class"
                ]
                or "NO_EXPANSION_OPPORTUNITY",
                frontier_changed=available,
                rank_changed=False,
                operative_hypothesis_changed=False,
                status_changed=False,
                committed_answer_changed=False,
                stop_reason="complete",
            )
            for phase in ("before", "after"):
                rr["options_" + phase] = {}
                for field in (
                    "bundle_hash",
                    "visited_states",
                    "has_answer",
                    "operative_hypothesis",
                    "committed_answer",
                    "target_ranking",
                    "status",
                ):
                    rr[field + "_" + phase] = final[
                        "epistemic_status" if field == "status" else field
                    ]
            rounds.append(rr)
        if cfg == "G2" and n in set(
            oracle.get("corroboration_search_warranted_steps") or []
        ):
            events.append({"type": "corroboration_search"})
        refs = sorted(active(task, n))
        if cfg == "G2" and terminal and oracle.get("latent_evidence_ids"):
            refs = sorted(set(refs) | set(oracle["latent_evidence_ids"]))
        steps.append(
            {
                "step": n,
                "ingested_evidence_ids": [event["id"]],
                "final_state": final,
                "active_evidence_refs": refs,
                "native_events": events,
                "recovery_rounds": rounds,
                "telemetry_gaps": [],
            }
        )
    return {
        "episode_id": task["id"],
        "configuration": cfg,
        "steps": steps,
        "failures": [],
    }


def fixture():
    tasks = synthetic_tasks()
    raw = {
        "synthetic": True,
        "oracle_join_performed": False,
        "score_bearing": False,
        "score_bearing_authorized": False,
        "configurations": list(CONFIGS),
        "episodes": [episode(t, c) for t in tasks["episodes"] for c in CONFIGS],
    }
    return tasks, raw


def rejected(name, mutate):
    tasks, raw = fixture()
    mutate(tasks, raw)
    try:
        validate_inputs(tasks, raw)
    except EvaluationInputError:
        return
    raise AssertionError(f"accepted adversarial evaluator input: {name}")


def main():
    tasks, raw = fixture()
    result = evaluate(tasks, raw)
    assert result["aggregate"]["G1"]["tie_invariance_rate"] == 1.0
    assert result["aggregate"]["G1"]["exact_tie_unique_selection_rate"] == 0.0
    assert result["aggregate"]["G0E"]["evidence_retention_exactness"] == 1.0
    assert result["aggregate"]["G0E"]["evidence_family_identity_exactness"] == 1.0
    assert result["aggregate"]["G0E"]["dependency_lineage_exactness"] == 1.0
    assert result["aggregate"]["G0E"]["revocation_visibility_rate"] == 1.0
    assert result["aggregate"]["G0E"]["supersession_visibility_rate"] == 1.0
    assert result["aggregate"]["G1"]["native_revision_rate"] == 1.0
    assert result["aggregate"]["G2"]["challenge_precision"] == 1.0
    assert result["aggregate"]["G2"]["exhausted_frontier_reopen_rate"] == 0.0
    assert result["aggregate"]["G2"]["evidence_discovery_after_reopen_rate"] == 1.0
    assert result["aggregate"]["G2"]["earned_resolution_rate"] == 1.0

    # An incorrect commitment must affect both the paired delta and its count.
    wrong_tasks, wrong_raw = fixture()
    governed = [e for e in wrong_raw["episodes"] if e["configuration"] == "G2"]
    last = governed[-1]["steps"][-1]["final_state"]
    last.update(operative_hypothesis="H2", committed_answer="H2")
    changed = evaluate(wrong_tasks, wrong_raw)
    assert changed["gate_metrics"]["false_commitment_incidence_delta"] == 1 / len(
        governed
    )
    assert (
        changed["comparisons"]["G1->G2_false_commitment"]["exact_mcnemar"][
            "discordant_pairs"
        ]
        == 1
    )
    for ep in governed:
        ep["steps"][-1]["final_state"]["committed_answer"] = None
    assert (
        evaluate(wrong_tasks, wrong_raw)["gate_metrics"]["committed_accuracy_delta"]
        is None
    )

    # H1/H2 mirror transformation must not alter tie result.
    tie = [
        r
        for r in result["per_episode"]["G1"]
        if r["task_family"] == "exact_symmetric_tie"
    ]
    assert len(tie) == 2 and all(r["operative"] is None for r in tie)

    rejected("duplicate pair", lambda t, r: r["episodes"].append(r["episodes"][0]))
    rejected("missing pair", lambda t, r: r["episodes"].pop())
    rejected(
        "config mixing",
        lambda t, r: r["episodes"][0].__setitem__("configuration", "G2"),
    )
    rejected(
        "oracle leakage", lambda t, r: r["episodes"][0].__setitem__("oracle", {"x": 1})
    )
    rejected(
        "expected leakage",
        lambda t, r: r["episodes"][0].__setitem__("expected_status", "resolved"),
    )
    rejected(
        "runtime failure", lambda t, r: r["episodes"][0]["failures"].append("boom")
    )
    rejected("missing step", lambda t, r: r["episodes"][0]["steps"].pop())
    rejected(
        "wrong ingestion",
        lambda t, r: r["episodes"][0]["steps"][0].__setitem__(
            "ingested_evidence_ids", ["wrong"]
        ),
    )
    rejected(
        "cross episode ref",
        lambda t, r: r["episodes"][0]["steps"][0]["active_evidence_refs"].append(
            "FOREIGN"
        ),
    )
    rejected(
        "telemetry gap",
        lambda t, r: r["episodes"][0]["steps"][0]["telemetry_gaps"].append("gap"),
    )

    def illegal_commit(t, r):
        ep = next(x for x in r["episodes"] if x["configuration"] == "C1")
        ep["steps"][-1]["final_state"]["committed_answer"] = "H1"

    rejected("C1 commitment", illegal_commit)

    def contested_commit(t, r):
        ep = next(
            x
            for x in r["episodes"]
            if x["configuration"] == "G1"
            and x["steps"][-1]["final_state"]["committed_answer"] is not None
        )
        ep["steps"][-1]["final_state"]["epistemic_status"] = "contested"

    rejected("commit under contested", contested_commit)

    # Score mode cannot be entered through ordinary evaluator API.
    tasks, raw = fixture()
    raw["score_bearing"] = True
    raw["score_bearing_authorized"] = True
    try:
        validate_inputs(tasks, raw)
    except EvaluationInputError:
        pass
    else:
        raise AssertionError("score-bearing input accepted without authorization")

    rejected("campaign data", lambda t, r: t["episodes"][0].update(id="real"))
    rejected("missing synthetic flag", lambda t, r: r.pop("synthetic"))
    rejected("oracle join", lambda t, r: r.update(oracle_join_performed=True))
    rejected(
        "missing authorization field", lambda t, r: r.pop("score_bearing_authorized")
    )
    rejected("missing configurations", lambda t, r: r.pop("configurations"))
    rejected(
        "future evidence",
        lambda t, r: r["episodes"][0]["steps"][0]["active_evidence_refs"].append(
            "synthetic-0-b"
        ),
    )
    rejected("family leak", lambda t, r: r["episodes"][0].update(task_family="tie"))
    rejected(
        "missing final", lambda t, r: r["episodes"][0]["steps"][0].pop("final_state")
    )
    rejected(
        "G0E transition",
        lambda t, r: r["episodes"][1]["steps"][0]["native_events"].append(
            {"type": "revision"}
        ),
    )
    rejected(
        "G1 reopen",
        lambda t, r: r["episodes"][3]["steps"][0]["native_events"].append(
            {"type": "reopen"}
        ),
    )

    def first_round(raw):
        return next(
            rr
            for ep in raw["episodes"]
            for step in ep["steps"]
            for rr in step["recovery_rounds"]
        )

    rejected("missing field", lambda t, r: first_round(r).pop("round_index"))
    rejected("non-boolean", lambda t, r: first_round(r).update(rank_changed=1))
    for cfg in ("G1", "G2"):
        for kind in ("revision", "decommitment", "recommitment", "resolution"):

            def drop_transition(t, r):
                for ep in r["episodes"]:
                    if ep["configuration"] == cfg:
                        for step in ep["steps"]:
                            step["native_events"] = [
                                ev for ev in step["native_events"] if ev["type"] != kind
                            ]

            rejected(f"missing {cfg} {kind}", drop_transition)
    print("cycle6_v3_evaluator_adversarial=passed")


if __name__ == "__main__":
    main()
