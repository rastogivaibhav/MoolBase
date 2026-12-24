"""Score the opt-in induction engine. Only opaque evidence crosses stdin."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from induction_data import DATA


def require(condition, context):
    if not condition:
        raise ValueError(context)


def cases():
    tables = json.loads(DATA.read_text(encoding="utf8"))
    for name, rows in tables.items():
        require(len(rows) == len({r[0] for r in rows}) == len({r[1] for r in rows}) == 30, name)
        require(all(bool(row[4]) == (i < 4) for i, row in enumerate(rows)), name)
        roles = ("p7", "p2", "p9", "p4") if name == "air" else ("p4", "p9", "p2", "p7")
        left, right, target, no = roles
        gold = {(x, value) for x, _, _, value, _ in rows[4:]}
        if name == "2012":
            require(gold == {(r[0], r[3]) for r in tables["2013"][4:]}, "season split")
        for mode in (["stale"] if name == "2012" else ["current", "missing", "ambiguous"]):
            edges = set()
            for i, (x, k, mapped, value, denial) in enumerate(rows):
                edges.add((x, left, k))
                if mode != "missing" or i != 4:
                    edges.add((k, right, mapped))
                if mode == "ambiguous":
                    edges.add((x, "p1", k))
                if i < 4:
                    require(value != denial, "contradiction")
                    edges.update([(x, target, value), (x, no, denial)])
            held = {x for x, _ in gold}
            require(not any(x in held and p in (target, no) for x, p, _ in edges), "leak")
            yield name + "-" + mode, roles, sorted(edges), gold


def native(driver, roles, edges):
    payload = " ".join(roles[2:]) + "\n" + "".join(" ".join(e) + "\n" for e in edges)
    with tempfile.TemporaryDirectory() as root:
        lines = subprocess.check_output([driver, str(Path(root) / "db")],
                                        input=payload, text=True, timeout=60).splitlines()
    checks, ns = map(int, lines[0].split())
    return {tuple(line.split()) for line in lines[1:]}, ns, checks


def score(pred, gold):
    hits = len(pred & gold)
    subjects = {x for x, _ in gold}
    return dict(correct=hits, errors=len(pred - gold), total=len(gold),
                abstain=len(subjects - {x for x, _ in pred}),
                precision=hits / len(pred) if pred else None, recall=hits / len(gold))


def main(driver):
    for name, roles, edges, gold in cases():
        pred, ns, checks = native(driver, roles, edges)
        result = score(pred, gold)
        print(name, json.dumps(dict(result, median_ns=ns, checks=checks)), flush=True)
        require(result["errors"] == int(name == "2012-stale"), name)
        if name.endswith("ambiguous"):
            require(not pred, name)
        elif name.endswith("missing"):
            require(result["abstain"] == 1 and result["correct"] == 25, name)
        else:
            require(len(pred) == 26 and not result["abstain"], name)


if __name__ == "__main__":
    main(sys.argv[1])
