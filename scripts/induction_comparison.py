"""Compare P2 against direct memory, supplied joins and matched rule search."""
from collections import defaultdict
from importlib.metadata import version
import json
from statistics import median
import sys
from time import perf_counter_ns

from induction_tables import cases, native, require, score


def timed(evaluate):
    pred = evaluate()
    samples = []
    for _ in range(5):
        start = perf_counter_ns()
        replay = evaluate()
        samples.append(perf_counter_ns() - start)
        require(pred == replay, "unstable answers")
    return pred, median(samples)


def labelled(edges, p):
    return {(x, y) for x, r, y in edges if r == p}


def joined(edges, left, right):
    return {(x, z) for x, y in labelled(edges, left)
            for k, z in labelled(edges, right) if k == y}


def select(paths, edges, target, no):
    yes = labelled(edges, target)
    negative = labelled(edges, no)
    if len({x for x, _ in yes}) < 2 or not negative:
        return set()
    candidates = [links for body, links in paths.items()
                  if not {target, no}.intersection(body) and
                  yes <= links and not negative.intersection(links)]
    if len(candidates) != 1:
        return set()
    return {(x, y) for x, y in candidates[0] - yes if x != y}


def reference(edges, target, no):
    names = {r for _, r, _ in edges} - {target, no}
    return select({(a, b): joined(edges, a, b) for a in names for b in names},
                  edges, target, no)


def memory(edges, roles):
    from langgraph.store.memory import InMemoryStore
    store = InMemoryStore()
    left, right, target, _ = roles
    for i, (x, p, y) in enumerate(edges):
        store.put(("facts",), str(i), dict(x=x, p=p, y=y))

    def read(p):
        hits = store.search(("facts",), filter={"p": p}, limit=len(edges))
        return {(h.value["x"], h.value["y"]) for h in hits}

    def traverse():
        second = read(right)
        return {(x, z) for x, k in read(left) for j, z in second if k == j}

    yield "memory_direct", timed(lambda: read(target))
    yield "memory_given", timed(traverse)


def datalog(edges, roles):
    from pyDatalog import pyDatalog as logic
    left, right, target, no = roles
    logic.clear()
    for x, p, y in edges:
        logic.assert_fact("edge", x, p, y)
    logic.load("answer(X,Z) <= edge(X,'" + left + "',Y) & edge(Y,'" + right + "',Z)")

    logic.load("paths(X,A,B,Z) <= edge(X,A,Y) & edge(Y,B,Z)")

    def supplied():
        result = logic.ask("answer(X,Z)")
        return set(result.answers) if result else set()

    def search():
        result = logic.ask("paths(X,A,B,Z)")
        paths = defaultdict(set)
        if result:
            for x, a, b, z in result.answers:
                paths[a, b].add((x, z))
        return select(paths, edges, target, no)

    yield "datalog_given", timed(supplied)
    yield "datalog_search", timed(search)


def main(driver, external):
    if external:
        print(json.dumps({p: version(p) for p in ("pyDatalog", "langgraph-checkpoint")}))
    for name, roles, edges, gold in cases():
        left, right, target, no = roles
        known = labelled(edges, target)
        supplied = joined(edges, left, right) - known
        inferred = reference(edges, target, no)
        pred, ns, _ = native(driver, roles, edges)
        require(pred == inferred, name + " search disagreement")
        require(len(supplied) == (25 if name.endswith("missing") else 26), name)
        results = [("moolbase", (pred, ns))]
        if external:
            results.extend(memory(edges, roles))
            results.extend(datalog(edges, roles))
        for engine, (raw, duration) in results:
            novel = raw - known
            if engine == "memory_direct":
                require(raw == known, name)
            elif engine.endswith("_given"):
                require(novel == supplied, name + " supplied disagreement")
            else:
                require(novel == inferred, name)
            print(json.dumps(dict(score(novel, gold), engine=engine, case=name,
                                  median_ns=duration), sort_keys=True))


if __name__ == "__main__":
    require(len(sys.argv) == 3 and sys.argv[2] in ("--offline", "--external"), "mode required")
    main(sys.argv[1], sys.argv[2] == "--external")
