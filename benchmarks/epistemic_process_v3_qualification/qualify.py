"""Exercise the synthetic evaluator against the current V3 contracts."""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent

import test_evaluator_adversarial_v3
import test_evaluator_claim_coverage_v3
import test_statistics_v3
from evaluate_v3_candidate import CONFIGS, CONTRACT, FORBIDDEN_RAW_KEYS, REQUIRED_ROUND
from statistics_v3 import ALPHA, BOOTSTRAP_RESAMPLES, BOOTSTRAP_SEED
from synthetic_v3 import synthetic_tasks


def main():
    if not __debug__:
        raise SystemExit("Qualification requires assertions enabled")
    plan = json.loads(
        (ROOT.parent / "epistemic_process_v3/statistics_plan_v3.json").read_text()
    )
    assert (
        plan["score_bearing_authorized"]
        is CONTRACT["score_bearing_authorized"]
        is False
    )
    assert (
        CONTRACT["score_runs_allowed"] == 0
        and CONTRACT["score_workflow_exists"] is False
    )
    assert plan["alpha"] == ALPHA
    assert (
        plan["bootstrap_seed"]
        == CONTRACT["statistics"]["bootstrap_seed"]
        == BOOTSTRAP_SEED
    )
    assert (
        plan["bootstrap_resamples"]
        == CONTRACT["statistics"]["bootstrap_resamples"]
        == BOOTSTRAP_RESAMPLES
    )
    matrix = CONTRACT["synthetic_matrix"]
    assert matrix["configurations"] == list(CONFIGS)
    assert matrix["expected_pairs"] == len(CONFIGS) * len(synthetic_tasks()["episodes"])
    assert set(CONTRACT["required_recovery_fields"]) <= REQUIRED_ROUND
    assert set(CONTRACT["forbidden_raw_fields"]) == FORBIDDEN_RAW_KEYS
    test_statistics_v3.main()
    test_evaluator_adversarial_v3.main()
    test_evaluator_claim_coverage_v3.main()
    print("Synthetic qualification passed. No campaign inputs or outcomes evaluated.")


if __name__ == "__main__":
    main()
