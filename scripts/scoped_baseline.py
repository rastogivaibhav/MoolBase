"""Paired scoring of ordinary skills and scoped answers using the frozen worlds."""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

from idle_baseline import evaluate, probes, require, world


def compare(driver, scorer, seed, other=None):
    axioms, tasks = world(seed)
    if other is not None:
        axioms["witness", "p"] = ["u"] * other
        axioms["witness", "r"] = ["p", "v"]
        tasks = [t for t in tasks if t[0] == "single"]
    payload = "".join(" ".join([s, out] + fs) + "\n" for (s, out), fs in axioms.items())
    result = dict(seed=seed, other_exponent=other)
    with tempfile.TemporaryDirectory() as root:
        root = Path(root)

        def run(mode, path, text=None):
            cmd = [scorer, path] if mode == "local" else [driver, mode, path, "0"]
            return subprocess.run(cmd, input=text, text=True,
                                  stdin=subprocess.DEVNULL if text is None else None,
                                  stdout=subprocess.PIPE, timeout=90, check=True).stdout.splitlines()

        run("seed", root / "start", payload)
        modes = ["idle"] if other else ["static", "idle", "sync"]
        for mode in modes:
            run(mode, shutil.copytree(root / "start", root / mode))
        cases = list(probes(seed, axioms, tasks))
        questions = "".join(line + "\n" for _, line, _ in cases)
        for mode in modes:
            path = root / mode
            before = run("score", path, questions)
            skill = evaluate(before, axioms, cases)[0]
            proof = run("local", path, questions)
            times, ancestors, answers = zip(*(line.split(" ", 2) for line in proof))
            rules = [line for line in before if not line.startswith("answer")]
            local = evaluate(rules + list(answers), axioms, cases)[0]
            require(run("score", path, questions) == before, "skill or rule drift")
            again = run("local", path, questions)
            require([line.split(" ", 1)[1] for line in proof] ==
                    [line.split(" ", 1)[1] for line in again], "reopen drift")
            count = 1 if other else 5
            require(local.get("correct_rows", 0) == (0 if mode == "static" else count * 32),
                    "deduction coverage")
            require(skill.get("correct_rows", 0) ==
                    (0 if mode == "static" or other == 6 else 32 if other else 128),
                    "two-scope gate changed")
            result[mode] = dict(skill=skill, deduction=local, batch_ns=list(map(int, times)),
                                seed_counts=list(map(int, ancestors)))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("driver", type=Path)
    parser.add_argument("scorer", type=Path)
    args = parser.parse_args()
    for seed in range(4101, 4111):
        print(json.dumps(compare(args.driver.resolve(), args.scorer.resolve(), seed)), flush=True)
    for seed in range(5101, 5106):
        for other in (6, 7):
            print(json.dumps(compare(args.driver.resolve(), args.scorer.resolve(), seed, other)), flush=True)
