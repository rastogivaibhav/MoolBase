"""P6: season bounds supplied by the host, separate from held-out outcomes."""
from itertools import combinations
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from induction_routing import dispatch, evaluate
from induction_tables import cases, require


def season(year):
    return (f"{year}-01-01T00:00:00Z", f"{year}-12-31T23:59:59.999999999Z")


def measure(driver, roles, evidence, jobs, labels, instant):
    _, lookup, target, no = roles
    payload = f"{target} {no} {lookup} {instant}\n"
    payload += "".join(" ".join(row) + "\n" for row in sorted(evidence))
    with tempfile.TemporaryDirectory() as tmp:
        lines = subprocess.check_output([driver, str(Path(tmp) / "db"), "--dated"],
                                        input=payload, text=True, timeout=60).splitlines()
    actions = dispatch(jobs, [line.split() for line in lines[1:]])
    return evaluate(jobs, actions, labels)


def main(driver):
    tables = {name: (roles, edges, gold) for name, roles, edges, gold in cases()}
    roles, current, gold = tables["2013-current"]
    _, stale, _ = tables["2012-stale"]
    left, lookup, target, _ = roles
    test = {x for x, p, _ in current if p == left} - {x for x, p, _ in current if p == target}
    jobs = list(combinations(sorted(test), 2))
    require(len(jobs) == 325, "split")
    fixed = [(*edge, "-", "-") for edge in current if edge[1] != lookup]
    now = {e for e in current if e[1] == lookup}
    old = {e for e in stale if e[1] == lookup}
    require(len(now - old) == len(old - now) == 1, "drift")
    start, end = season(2013)
    dated = [(*e, start, end) for e in now]
    expired = [(*e, *season(2012)) for e in old]
    controls = {
        "current": (dated, start, 325),
        "inclusive_end": (dated, end, 325),
        "expired": (expired, start, 0),
        "future": (dated, season(2012)[1], 0),
        "undated": ([(*e, "-", "-") for e in old], start, 0),
        "both": (expired + dated, start, 325),
        "missing_end": ([(*e, start, end if e in old else "-") for e in now], start, 300),
        "missing_start": ([(*e, start if e in old else "-", end) for e in now], start, 300),
        "overlap": (dated + [(*e, start, end) for e in old - now], start, 300),
        "false_current": ([(*e, start, end) for e in old], start, 300),
    }
    for name, (rows, instant, expected) in controls.items():
        result = measure(driver, roles, fixed + rows, jobs, dict(gold), instant)
        print(json.dumps(dict(case=name, **result)), flush=True)
        wrong = name == "false_current"
        require(result == dict(correct=expected, deferred=0 if wrong else 325-expected,
                               unsafe=13 if wrong else 0, wasted=12 if wrong else 0), name)


if __name__ == "__main__":
    main(sys.argv[1])
