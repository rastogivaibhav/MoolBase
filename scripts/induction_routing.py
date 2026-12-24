"""P4. Keep routing actions separate from label-based evaluation."""
from collections import defaultdict
from itertools import combinations
import json
import sys

from induction_comparison import joined, labelled
from induction_tables import cases, native, require


def dispatch(jobs, facts):
    queues = defaultdict(set)
    for job, queue in facts:
        queues[job].add(queue)
    actions = []
    for a, b in jobs:
        if len(queues[a]) != 1 or len(queues[b]) != 1:
            actions.append("defer")
        else:
            actions.append("combine" if queues[a] == queues[b] else "split")
    return actions


def evaluate(jobs, actions, labels):
    require(len(jobs) == len(actions), "incomplete actions")
    counts = dict(correct=0, unsafe=0, wasted=0, deferred=0)
    for (a, b), action in zip(jobs, actions):
        same = labels[a] == labels[b]
        if action == "defer":
            counts["deferred"] += 1
        elif (action == "combine") == same:
            counts["correct"] += 1
        else:
            counts["unsafe" if action == "combine" else "wasted"] += 1
    return counts


def main(driver):
    for name, roles, edges, gold in cases():
        left, right, target, _ = roles
        observed = labelled(edges, target)
        subjects = {x for x, p, _ in edges if p == left} - {x for x, _ in observed}
        jobs = list(combinations(sorted(subjects), 2))
        require(len(jobs) == 325, name)
        inferred, _, _ = native(driver, roles, edges)
        plans = dict(observed=dispatch(jobs, observed),
                     split=["split"] * len(jobs), combine=["combine"] * len(jobs),
                     induced=dispatch(jobs, inferred),
                     supplied=dispatch(jobs, joined(edges, left, right)))
        require(subjects == set(dict(gold)), name)
        scores = {k: evaluate(jobs, v, dict(gold)) for k, v in plans.items()}
        require(scores["observed"]["deferred"] == 325, name)
        require(scores["split"]["correct"] + scores["combine"]["correct"] == 325, name)
        if name.endswith("ambiguous"):
            require(scores["induced"]["deferred"] == scores["supplied"]["correct"] == 325, name)
        else:
            require(plans["induced"] == plans["supplied"], name)
            deferred = 25 if name.endswith("missing") else 0
            errors = 25 if name.endswith("stale") else 0
            require(scores["induced"]["deferred"] == deferred and
                    scores["induced"]["correct"] == 325 - deferred - errors, name)
        print(json.dumps(dict(case=name, scores=scores), sort_keys=True))


if __name__ == "__main__":
    main(sys.argv[1])
