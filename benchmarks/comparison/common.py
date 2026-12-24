"""Matched inputs, the facts every store must preserve, and the one application policy."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SCENARIOS = ROOT.parents[1] / "examples/customer_showcase/scenarios.json"
# The frozen P16 task each published scenario answers, as an index into the fit prompts.
TASKS = {"incident": 0, "memory": 1, "conflict": 3}
# The published fixtures intend the second hypothesis to win; verify.py asserts the same.
INTENDED = 2


class Rejected(Exception):
    """An invalid event was refused and nothing was written."""

    def __init__(self, reason, enforced_by="adapter"):
        super().__init__(reason)
        self.enforced_by = enforced_by


def scenarios(path=SCENARIOS):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def view(records, hypotheses=2):
    """Reduce stored records (id, target, family, kind, state, verified) to comparable facts."""
    active = [r for r in records if r["state"] == "active"]
    supporting = [r for r in active if r["kind"] in ("support", "supersede")]

    def families(rows, target):
        return len({r["family"] for r in rows if r["target"] == target})

    return {
        "active": sorted(r["id"] for r in active),
        "support": [families(supporting, t) for t in range(hypotheses)],
        "verified": [families([r for r in supporting if r["verified"]], t) for t in range(hypotheses)],
        "refuted": [any(r["target"] == t and r["kind"] == "refute" and r["verified"] for r in active)
                    for t in range(hypotheses)],
    }


def decide(facts):
    """Application policy for stores without a reasoning layer. 1-based answer, 0 means none.

    Drop refuted hypotheses, then take the unique largest count of verified source families.
    This is one reasonable policy. It is not MoolBase's and is not ground truth.
    """
    counts = [0 if refuted else n for n, refuted in zip(facts["verified"], facts["refuted"])]
    best = max(counts)
    return counts.index(best) + 1 if best and counts.count(best) == 1 else 0


def expected(events):
    """Facts implied by the event log after each event, independent of every store."""
    records, steps = {}, []
    for e in events:
        if e["retire"]:
            records[e["retire"]]["state"] = "retired"
        records[e["id"]] = dict(e, state="audit_only" if e["kind"] == "revoke" else "active")
        steps.append(view(records.values()))
    return steps
