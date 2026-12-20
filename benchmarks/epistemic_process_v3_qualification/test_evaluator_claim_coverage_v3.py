#!/usr/bin/env python3
from __future__ import annotations

import json
from pathlib import Path

from evaluate_v3_candidate import evaluate
from epistemic_process_v3.claim_gate_v3 import evaluate_claims
from test_evaluator_adversarial_v3 import fixture

ROOT = Path(__file__).resolve().parents[1] / "epistemic_process_v3"


def main():
    tasks, raw = fixture()
    result = evaluate(tasks, raw)
    gates = json.loads((ROOT / "claim_gates_v3.json").read_text())
    # Missing evaluator-derived metrics must fail here via KeyError.
    assert result["synthetic"] and not result["score_bearing"]
    assert set(gates["derived_metrics"]) <= result["gate_metrics"].keys()
    assert all(value is not None for value in result["gate_metrics"].values())
    evaluated = evaluate_claims(result["gate_metrics"], gates)
    assert set(evaluated["claims"]) == set(gates["claims"])
    assert all(
        v["status"] in {"EARNED", "NOT_EARNED", "INELIGIBLE_DESIGN"}
        for v in evaluated["claims"].values()
    )
    print(
        "cycle6_v3_claim_metric_coverage=passed claims=" + str(len(evaluated["claims"]))
    )


if __name__ == "__main__":
    main()
