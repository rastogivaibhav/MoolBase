"""Offline consistency checks for the frozen P2 evidence and exploratory controls."""

import hashlib
import json
from pathlib import Path
from statistics import median

from idle_baseline import evaluate, probes, require, world


def read(name):
    path = Path(__file__).resolve().parents[1] / "reports" / "idle-baseline" / name
    return [json.loads(line) for line in path.read_text(encoding="utf8").splitlines()]


def negative_controls():
    axioms, tasks = world(4101)
    cases = list(probes(4101, axioms, tasks))
    seeds = [" ".join(["seed", s, out] + fs) for (s, out), fs in axioms.items()]
    answers = ["answer"] * len(cases)
    evaluate(seeds + answers, axioms, cases)
    _, scope, r, x, y = tasks[0]
    for bad in (seeds[1:] + answers, seeds + answers[:-1],
                seeds + ["answer 0"] + answers[1:],
                seeds + ["answer", "answer 1"] + answers[2:],
                seeds + [f"derived {scope} {r} {x} {y}"] + answers):
        try:
            evaluate(bad, axioms, cases)
        except ValueError:
            continue
        raise ValueError("oracle accepted a corrupted record")


def main():
    negative_controls()
    rows = read("worlds.jsonl")
    require([r["seed"] for r in rows] == list(range(4101, 4111)), "missing world")
    for row in rows:
        axioms, _ = world(row["seed"])
        inputs = "".join(" ".join([s, out] + fs) + "\n" for (s, out), fs in axioms.items())
        require(hashlib.sha256(inputs.encode()).hexdigest() == row["seed_sha256"], "seed drift")
        require(row["closure_tasks"] == 5, "closure total")
        require(row["static"]["score"] == dict(derived=0, missed=5, unsupported_abstentions=7),
                "static drift")
        trace = row["idle"]["trace"]
        hold = 600 if row["seed"] == 4110 else 2
        require(int(trace[-1][1]) - int(trace[0][1]) >= hold * 1000, "short hold")
        require(all(t[3:] == trace[0][3:] for t in trace), "activity")
        require(row["restart"][3] == trace[0][3], "snapshot changed")
        require(row["idle"]["score"] == row["sync"]["score"], "score difference")
        require(trace[0][3:] == row["sync"]["trace"][0][3:], "work difference")
    for mode in ("static", "idle", "sync"):
        totals = {k: sum(r[mode]["score"].get(k, 0) for r in rows)
                  for k in ("pair", "deep", "single", "missed", "correct_rows",
                            "unsupported_abstentions", "derived")}
        print(mode, totals)
        print("median ms, CPU us, disk growth bytes",
              median(int(r[mode]["trace"][0][1]) for r in rows),
              median(float(r[mode]["trace"][0][2]) for r in rows),
              median(r[mode]["bytes"] - r["initial_bytes"] for r in rows))
    long = rows[-1]["idle"]["trace"]
    print("long hold CPU us", float(long[-1][2]) - float(long[0][2]))
    witnesses = read("witness.jsonl")
    require([(r["seed"], r["other_exponent"]) for r in witnesses] ==
            [(s, e) for s in range(5101, 5106) for e in (6, 7)], "missing contrast")
    for r in witnesses:
        require(r["target_derived"] and r["unsupported"] == 1, "witness invariant")
        require(r["target_rows"] == (32 if r["other_exponent"] == 7 else 0), "witness result")


if __name__ == "__main__":
    main()
