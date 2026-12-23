"""Sealed, offline product-rule baseline. Run on a Linux research build."""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import random
import shutil
import subprocess
import tempfile


def world(seed):
    rng = random.Random(seed)
    axioms, tasks = {}, []
    n = rng.randint(2, 4)
    for kind in ("pair", "pair", "deep", "deep", "single", "missing"):
        tag = str(rng.getrandbits(48))
        s, x, y, p, q, r = [letter + tag for letter in "sxypqr"]
        axioms[s, p] = [x] * (7 if kind == "single" else n)
        if kind == "deep":
            axioms[s, q] = [p, y]
            axioms[s, r] = [q, y]
        elif kind != "missing":
            axioms[s, r] = [p, y]
        tasks.append((kind, s, r, x, y))
    keys = list(axioms)
    rng.shuffle(keys)
    return {k: axioms[k] for k in keys}, tasks


def expand(axioms, scope, symbol):
    if (scope, symbol) not in axioms:
        return Counter([symbol])
    result = Counter()
    for factor in axioms[scope, symbol]:
        result.update(expand(axioms, scope, factor))
    return result


def probes(seed, axioms, tasks):
    rng = random.Random(seed ^ 0xC0FFEE)
    for kind, scope, r, x, y in tasks:
        for name, output in ((kind, r), ("foreign", "rforeign")):
            pairs = [(rng.randint(-5, 5), rng.randint(-5, 5)) for _ in range(32)]
            powers = expand(axioms, scope, output)
            truth = None
            if set(powers) == {x, y}:
                truth = [a ** powers[x] * b ** powers[y] for a, b in pairs]
            yield name, " ".join([scope, output, x, y] + [str(v) for ab in pairs for v in ab]), truth


def require(condition, message):
    if not condition:
        raise ValueError(message)


def evaluate(lines, axioms, cases):
    answers, original, derived = [], {}, []
    for line in lines:
        label, *fields = line.split()
        if label == "answer":
            answers.append(list(map(int, fields)))
            continue
        s, out, *factors = fields
        if label == "seed":
            require((s, out) not in original, "duplicate primitive")
            original[s, out] = sorted(factors)
        else:
            require(label == "derived" and (s, out) in axioms, "unexpected rule")
            rhs = Counter()
            for f in factors:
                require(f != out and any(f in v for (scope, _), v in axioms.items() if scope == s),
                        "unrecognized factor")
                rhs.update(expand(axioms, s, f))
            require(rhs == expand(axioms, s, out), "false derived rule")
            derived.append(line)
    require(original == {k: sorted(v) for k, v in axioms.items()}, "primitive drift")
    require(len(answers) == len(cases), "incomplete probes")
    counts = Counter()
    for (kind, _, truth), values in zip(cases, answers):
        if truth is None:
            require(not values, "unsupported answer")
            counts["unsupported_abstentions"] += 1
        elif values:
            require(values == truth, "wrong numeric answer")
            counts[kind] += 1
            counts["correct_rows"] += len(values)
        else:
            counts["missed"] += 1
    return dict(counts, derived=len(derived)), sorted(derived), answers


def disk(path):
    return sum(p.stat().st_size for p in path.rglob("*") if p.is_file())


def experiment(exe, seed, hold):
    with tempfile.TemporaryDirectory() as root:
        root = Path(root)

        def run(mode, path, seconds=0, payload=None):
            result = subprocess.run([exe, mode, path, str(seconds)], text=True, input=payload,
                                    stdin=subprocess.DEVNULL if payload is None else None,
                                    stdout=subprocess.PIPE, check=True, timeout=seconds + 90)
            return result.stdout.splitlines()

        axioms, tasks = world(seed)
        inputs = "".join(" ".join([s, out] + fs) + "\n" for (s, out), fs in axioms.items())
        run("seed", root / "start", payload=inputs)
        record = dict(seed=seed, seed_sha256=hashlib.sha256(inputs.encode()).hexdigest(),
                      initial_bytes=disk(root / "start"))
        for mode in ("static", "idle", "sync"):
            shutil.copytree(root / "start", root / mode)
        # No queries or evaluator labels in the worker process. Only the
        # scheduler status is polled. Each mode closes before evaluation.
        for mode in ("static", "idle", "sync"):
            raw = run(mode, root / mode, hold if mode == "idle" else 0)
            trace = [line.split() for line in raw]
            require(trace and all(row[3:] == trace[0][3:] for row in trace), "quiet work")
            record[mode] = dict(trace=trace, bytes=disk(root / mode))
        cases = list(probes(seed, axioms, tasks))
        questions = "".join(line + "\n" for _, line, _ in cases)
        record["closure_tasks"] = sum(t is not None for _, _, t in cases)
        require(record["closure_tasks"] == 5, "oracle mismatch")
        for mode in ("static", "idle", "sync"):
            path = root / mode
            result = evaluate(run("score", path, payload=questions), axioms, cases)
            record[mode]["score"] = result[0]
            if mode == "idle":
                restart = run("idle", path)[0].split()
                require(restart[3] == record[mode]["trace"][0][3], "restart writes")
                require(evaluate(run("score", path, payload=questions), axioms, cases) == result,
                        "restart drift")
                record["restart"] = restart
        return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    exe = args.binary.resolve()
    with args.output.open("x", encoding="utf8") as out:
        for seed in range(4101, 4111):
            result = experiment(exe, seed, 600 if seed == 4110 else 2)
            print(json.dumps(result, sort_keys=True), file=out, flush=True)
            print(seed, result["idle"]["score"], flush=True)


if __name__ == "__main__":
    main()
