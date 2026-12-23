"""Exploratory follow-up only. Change a second scope before sealing each DB."""

import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from idle_baseline import evaluate, probes, require, world


def witness_check(binary, seed, exponent):
    axioms, tasks = world(seed)
    single = next(t for t in tasks if t[0] == "single")
    _, scope, output, x, y = single
    axioms["witness", "p"] = ["u"] * exponent
    axioms["witness", "r"] = ["p", "v"]
    payload = "".join(" ".join([s, out] + fs) + "\n" for (s, out), fs in axioms.items())
    with tempfile.TemporaryDirectory() as root:
        def run(mode, text=None):
            return subprocess.run([binary, mode, root, "0"], text=True, input=text,
                                  stdin=subprocess.DEVNULL if text is None else None,
                                  stdout=subprocess.PIPE, check=True, timeout=90).stdout.splitlines()

        run("seed", payload)
        run("idle")
        cases = list(probes(seed, axioms, [single]))
        lines = run("score", "".join(line + "\n" for _, line, _ in cases))
        counts, derived, answers = evaluate(lines, axioms, cases)
        require(any(row.split()[1:3] == [scope, output] and
                    sorted(row.split()[3:]) == sorted([x] * 7 + [y]) for row in derived),
                "target identity missing")
        return dict(seed=seed, other_exponent=exponent, target_derived=True,
                    target_rows=len(answers[0]), unsupported=counts["unsupported_abstentions"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    for seed in range(5101, 5106):
        for exponent in (6, 7):
            print(json.dumps(witness_check(args.binary.resolve(), seed, exponent)), flush=True)
