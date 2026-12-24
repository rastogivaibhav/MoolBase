#!/usr/bin/env python3
"""Replay the three published scenarios through each store and record what each one did."""
import argparse
import hashlib
from importlib import metadata
import json
from pathlib import Path
import platform
import sqlite3
import statistics
import tempfile
import time

import common
import moolbase_arm
import sqlite_arm

FACTS = ("active", "support", "verified", "refuted")


def mismatches(steps, truth):
    return [{"step": i, "fact": k, "expected": t[k], "got": s[k]}
            for i, (s, t) in enumerate(zip(steps, truth)) for k in FACTS if s[k] != t[k]] + (
        [] if len(steps) == len(truth) else [{"step": "count", "expected": len(truth), "got": len(steps)}])


def replay_store(open_store, events):
    """Returns (facts after each event, facts after reopen, seconds)."""
    start = time.perf_counter()
    store = open_store()
    opened = time.perf_counter()
    try:
        steps = []
        for event in events:
            store.add(event)
            steps.append(store.read())
        applied = time.perf_counter()
        store.close()
        store.open()
        reopened = store.read()
    finally:
        store.close()
    end = time.perf_counter()
    phases = {"open": round(opened - start, 4), "events_and_reads": round(applied - opened, 4),
              "close_reopen_read_close": round(end - applied, 4)}
    return steps, reopened, end - start, store, phases


def replay(arm, scenario, args, root):
    events, hypotheses = scenario["events"], scenario["hypotheses"]
    if arm == "moolbase":
        start = time.perf_counter()
        code, states, _ = moolbase_arm.invoke(args.moolbase, events, hypotheses)
        seconds = time.perf_counter() - start
        if code or len(states) != len(events) + 2:
            raise RuntimeError(f"showcase failed with exit {code}")
        steps = [moolbase_arm.facts(s) for s in states[1:-1]]
        persisted = states[-1]["bundleHash"] == states[-2]["bundleHash"]
        return steps, moolbase_arm.facts(states[-1]), seconds, {"bundle_hash_unchanged": persisted}
    path = Path(tempfile.mkdtemp(dir=root)) / "store.db"
    if arm == "sqlite":
        steps, reopened, seconds, _, phases = replay_store(lambda: sqlite_arm.Store(path), events)
        return steps, reopened, seconds, {"phases": phases}
    import graphiti_arm
    pipeline = arm == "graphiti-pipeline"
    runtime, calls = graphiti_arm.llm(args.model, args.llm_base_url, args.llm_curl) if pipeline else (None, [])
    steps, reopened, seconds, store, phases = replay_store(
        lambda: graphiti_arm.Store(path, scenario["id"], hypotheses, runtime, pipeline), events)
    extra = {"phases": phases}
    if pipeline:
        extra.update(model_calls=len(calls), graphiti_actions=store.observations)
    return steps, reopened, seconds, extra


def negative_cases(events):
    first, copy = events[0], dict(events[0], id="copy-of-first", content="A copy of the first observation.")
    revoke = dict(first, id="bad-revoke", kind="revoke", retire="no-such-id")
    again = dict(first, id="revoke-first", kind="revoke", retire=first["id"])
    return [
        ("retire unknown id", [first], revoke),
        ("retire already retired id", [first, again], dict(again, id="revoke-again")),
        ("duplicate event id", [first], dict(first)),
        ("replacement with duplicate id keeps the old record", [first], dict(first, kind="supersede", retire=first["id"])),
        ("hypothesis out of range", [first], dict(first, id="bad-target", target=7)),
        ("blank source family", [first], dict(first, id="blank", family=" ")),
    ], copy


# What the published showcase must say for each case. Any other failure is not a rejection.
MOOLBASE_ERRORS = {
    "retire unknown id": "choose active evidence to retire",
    "retire already retired id": "choose active evidence to retire",
    "duplicate event id": "evidence ID already exists",
    "replacement with duplicate id keeps the old record": "evidence ID already exists",
    "hypothesis out of range": "target and certificate must be 0 or 1",
    "blank source family": "must not be blank",
}


def rejected_as_expected(case, code, error):
    return code != 0 and MOOLBASE_ERRORS[case] in (error or "")


def failures(report):
    """Failed replays and negative cases that did not behave, as short labels."""
    out = []
    for arm, entry in report["arms"].items():
        out += [f"{arm} {name} run {i}" for name, s in entry["scenarios"].items()
                for i, run in enumerate(s["runs"]) if "failed" in run]
        out += [f"{arm} {n['case']}" for n in entry.get("negative", [])
                if not n.get("rejected", n.get("passed")) or n.get("state_unchanged") is False]
    return out


def negatives(arm, scenario, args, root):
    events, hypotheses = scenario["events"], scenario["hypotheses"]
    cases, copy = negative_cases(events)
    results = []
    for name, setup, bad in cases:
        if arm == "moolbase":
            code, states, stderr = moolbase_arm.invoke(args.moolbase, setup + [bad], hypotheses)
            last = states[-1] if states and states[-1].get("ok") is False else {}
            error = last.get("error") or stderr[-200:]
            results.append({"case": name, "rejected": rejected_as_expected(name, code, error),
                            "enforced_by": "showcase adapter", "state_unchanged": None,
                            "error": error})
            continue
        path = Path(tempfile.mkdtemp(dir=root)) / "store.db"
        if arm == "sqlite":
            store = sqlite_arm.Store(path)
        else:
            import graphiti_arm
            store = graphiti_arm.Store(path, "negative", hypotheses)
        try:
            for event in setup:
                store.add(event)
            before = store.read()
            try:
                store.add(bad)
                results.append({"case": name, "rejected": False, "enforced_by": None,
                                "state_unchanged": store.read() == before})
            except common.Rejected as error:
                results.append({"case": name, "rejected": True, "enforced_by": error.enforced_by,
                                "state_unchanged": store.read() == before, "error": str(error)})
        finally:
            store.close()
    steps = replay(arm, dict(scenario, events=[events[0], copy]), args, root)[0]
    results.append({"case": "a copied family adds no support", "passed": steps[-1]["support"] == steps[0]["support"]})
    return results


def loc(path):
    """Non-blank lines that are not whole-line comments. A size cue, not an effort measure."""
    lines = [s.strip() for s in Path(path).read_text(encoding="utf-8").splitlines()]
    return sum(bool(s) and not s.startswith(("#", "//")) for s in lines)


def versions(args, arms):
    out = {"python": platform.python_version(), "platform": platform.platform(),
           "sqlite": sqlite3.sqlite_version,
           "scenarios_sha256": hashlib.sha256(args.scenarios.read_bytes()).hexdigest()}
    if "moolbase" in arms:
        out["moolbase_binary_sha256"] = hashlib.sha256(args.moolbase.read_bytes()).hexdigest()
    if any(a.startswith("graphiti") for a in arms):
        for name in ("graphiti-core", "falkordblite", "FalkorDB", "redis", "openai"):
            out[name] = metadata.version(name)
    if "graphiti-pipeline" in arms:
        out["model"] = args.model
    return out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="new JSON file")
    parser.add_argument("--arms", nargs="+", default=["moolbase", "sqlite", "graphiti-structured"],
                        choices=["moolbase", "sqlite", "graphiti-structured", "graphiti-pipeline"])
    parser.add_argument("--moolbase", type=Path, help="built moolbase_customer_showcase binary")
    parser.add_argument("--scenarios", type=Path, default=common.SCENARIOS)
    parser.add_argument("--repeat", type=int, default=5)
    parser.add_argument("--model", default="qwen2.5-coder:7b")
    parser.add_argument("--llm-base-url", default="http://127.0.0.1:11434/v1")
    parser.add_argument("--llm-curl", help="curl binary used to reach the model server")
    args = parser.parse_args()
    if "moolbase" in args.arms and not args.moolbase:
        parser.error("--moolbase is required for the moolbase arm")
    if args.output.exists():
        parser.error("output already exists")

    report = {"versions": versions(args, args.arms), "repeat": args.repeat, "arms": {}}
    with tempfile.TemporaryDirectory() as root:
        for arm in args.arms:
            results = {}
            for scenario in common.scenarios(args.scenarios):
                truth = common.expected(scenario["events"])
                runs = []
                for attempt in range(args.repeat):
                    try:
                        steps, reopened, seconds, extra = replay(arm, scenario, args, root)
                    except Exception as error:  # A failed run is a result, not a reason to drop the arm.
                        runs.append({"failed": f"{type(error).__name__}: {error}"[:500]})
                    else:
                        runs.append(dict(
                            seconds=round(seconds, 4), steps=steps, mismatches=mismatches(steps, truth),
                            final_answer=steps[-1]["answer"],
                            final_is_intended=steps[-1]["answer"] == common.INTENDED,
                            reopen_identical=reopened == steps[-1], **extra))
                    print(arm, scenario["id"], attempt, {k: v for k, v in runs[-1].items()
                          if k not in ("steps", "mismatches", "graphiti_actions")}, flush=True)
                times = [r["seconds"] for r in runs if "seconds" in r]
                results[scenario["id"]] = {
                    "p16_task_index": common.TASKS[scenario["id"]], "runs": runs,
                    "median_seconds": round(statistics.median(times), 4) if times else None}
            entry = {"scenarios": results}
            if arm != "graphiti-pipeline":  # The pipeline arm shares the structured adapter's guards.
                entry["negative"] = negatives(arm, common.scenarios(args.scenarios)[0], args, root)
            report["arms"][arm] = entry
    showcase = common.ROOT.parents[1] / "examples/customer_showcase/engine.cpp"
    report["adapter_lines"] = {
        "moolbase engine.cpp (includes JSON output and browser exports)": loc(showcase),
        "moolbase_arm.py (reads engine output)": loc(common.ROOT / "moolbase_arm.py"),
        "sqlite_arm.py": loc(common.ROOT / "sqlite_arm.py"),
        "graphiti_arm.py (both modes, embedder and model plumbing)": loc(common.ROOT / "graphiti_arm.py"),
        "shared policy and view (common.py, used by sqlite and graphiti)": loc(common.ROOT / "common.py")}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8")
    if failures(report):
        raise SystemExit("Failed: " + "; ".join(failures(report)))


if __name__ == "__main__":
    main()
