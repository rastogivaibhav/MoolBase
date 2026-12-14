#!/usr/bin/env python3
"""L13: native comparisons and optional real local-model benchmark."""
import argparse
import json
import subprocess
import time
import urllib.request
from urllib.parse import urlparse

AXIOMS = {"alpha": ["p = x*x", "r = p*y"],
          "beta": ["p = x*x", "r = p*y"],
          "single": ["p = x*x*x", "r = p*y"]}


def load_fixture(path):
    setup, metrics, tasks, retired = None, {}, [], False
    for line in subprocess.check_output([path], text=True, timeout=120).splitlines():
        f = line.split("\t")
        if f[0] == "setup":
            setup = dict(zip(("symbolic_ingest_ns", "compile_ns", "db_ingest_ns",
                              "learning_ns", "restart_ns"), map(int, f[1:])))
        elif f[0] == "metric":
            metrics[f[1]] = dict(zip(("answered", "correct", "cache_hits", "request_ns"), map(int, f[2:])))
        elif f[0] == "task":
            _, i, scope, x, y, expected, native, elapsed = f
            tasks.append(dict(id=int(i), scope=scope, x=int(x), y=int(y),
                              expected=int(expected), native=None if native == "-" else int(native),
                              native_ns=int(elapsed)))
        elif f == ["retirement", "pass"]:
            retired = True
        else:
            raise ValueError("unexpected fixture output")
    if setup is None or not retired or len(tasks) != 12 or [r["id"] for r in tasks] != list(range(12)):
        raise ValueError("incomplete fixture")
    if set(metrics) != {"symbolic", "compiled", "answer_cache", "moolbase", "moolbase_symbolic"}:
        raise ValueError("incomplete native metrics")
    for row in tasks:
        expected = calculator(row["scope"], row["x"], row["y"])
        if row["expected"] != expected or (row["native"] is not None and row["native"] != expected):
            raise ValueError("independent reference mismatch")
    return setup, metrics, tasks


def calculator(scope, x, y):
    # Independently evaluate the scoped source equations, not learned rules.
    values = {"x": x, "y": y}
    for equation in AXIOMS[scope]:
        name, rhs = equation.split(" = ")
        product = 1
        for factor in rhs.split("*"):
            product *= values[factor]
        values[name] = product
    return values["r"]


def call_model(args, row, route):
    scope, x, y = row["scope"], row["x"], row["y"]
    question = f"Calculate r in scope {scope} for x={x} and y={y}."
    full = "\n".join(k + ": " + "; ".join(v) for k, v in AXIOMS.items())
    if route == "tool":
        # Strong tool baseline: the model selects the local calculator target,
        # not the arithmetic. The host validates scope/output and calls the tool.
        prompt = full + "\n" + question + '\nSelect the calculator target only. Output must be the variable name r, not its expression or value. Return JSON with scope and output.'
        schema = {"type": "object", "properties": {"scope": {"type": "string", "enum": sorted(AXIOMS)}, "output": {"type": "string", "enum": ["r"]}},
                  "required": ["scope", "output"], "additionalProperties": False}
    else:
        context = full if route == "full_context" else scope + ": " + "; ".join(AXIOMS[scope])
        prompt = context + "\n" + question + '\nReturn JSON with an integer "answer".'
        schema = {"type": "object", "properties": {"answer": {"type": "integer"}},
                  "required": ["answer"], "additionalProperties": False}
    payload = {"model": args.model, "messages": [{"role": "user", "content": prompt}],
               "temperature": 0, "seed": 42, "max_tokens": 64, "stream": False,
               "response_format": {"type": "json_schema", "json_schema": {"name": "result", "strict": True, "schema": schema}}}
    req = urllib.request.Request(args.url, data=json.dumps(payload).encode(),
                                 headers={"Content-Type": "application/json"})
    start = time.perf_counter_ns()
    with urllib.request.urlopen(req, timeout=120) as response:
        reply = json.load(response)
    raw = reply["choices"][0]["message"]["content"]
    answer, tool_calls = None, 0
    try:
        obj = json.loads(raw)
        if route == "tool":
            if obj == {"scope": scope, "output": "r"}:
                answer = calculator(scope, x, y)
                tool_calls = 1
        elif set(obj) == {"answer"} and type(obj["answer"]) is int:
            answer = obj["answer"]
    except (TypeError, ValueError, KeyError):
        pass
    tokens = (reply.get("usage") or {}).get("total_tokens")
    if type(tokens) is not int or tokens < 0:
        tokens = None
    return dict(answer=answer, tokens=tokens, request_ns=time.perf_counter_ns()-start,
                model_calls=1, tool_calls=tool_calls, raw=raw, model=reply.get("model"), prompt=prompt)


def arm(args, rows, route):
    result = []
    cache = {}
    for row in rows:
        key = (row["scope"], row["x"], row["y"])
        if route == "hybrid" and row["native"] is not None:
            record = dict(answer=row["native"], tokens=0, request_ns=row["native_ns"],
                          model_calls=0, tool_calls=0, source="native")
        elif route == "retrieval_cache" and key in cache:
            start = time.perf_counter_ns()
            record = dict(answer=cache[key], tokens=0, request_ns=time.perf_counter_ns()-start,
                          model_calls=0, tool_calls=0, source="exact_cache")
        else:
            method = "retrieval" if route in ("hybrid", "retrieval_cache") else route
            record = call_model(args, row, method)
            if route == "hybrid":
                record["request_ns"] += row["native_ns"]
            record["source"] = "model"
            if route == "retrieval_cache" and record["answer"] is not None:
                cache[key] = record["answer"] # no oracle-assisted cache admission
        result.append(dict(id=row["id"], expected=row["expected"], correct=record["answer"]==row["expected"], **record))
    return dict(correct=sum(r["correct"] for r in result), total=len(result),
                model_calls=sum(r["model_calls"] for r in result),
                tool_calls=sum(r["tool_calls"] for r in result),
                native=sum(r["source"]=="native" for r in result),
                cache_hits=sum(r["source"]=="exact_cache" for r in result),
                tokens=sum(r["tokens"] for r in result) if all(r["tokens"] is not None for r in result) else None,
                request_ns=sum(r["request_ns"] for r in result), rows=result)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--fixture", required=True)
    p.add_argument("--mode", choices=["native", "model"], required=True)
    p.add_argument("--url", default="http://127.0.0.1:8080/v1/chat/completions")
    p.add_argument("--model", default="local-model")
    p.add_argument("--output")
    p.add_argument("--arms", nargs="+", choices=["full_context", "retrieval", "tool", "retrieval_cache", "hybrid"],
                   default=["full_context", "retrieval", "tool", "retrieval_cache", "hybrid"])
    args = p.parse_args()
    setup, metrics, tasks = load_fixture(args.fixture)
    report = dict(mode=args.mode, native_setup=setup, native_metrics=metrics,
                  native_tasks=1200, model_subset=tasks, retirement="pass",
                  model_arms={}, notes="Native timings exclude fixture construction except reported setup. Model subset separate from native workload. Exact-scope retrieval is a deterministic retrieval baseline, not vector RAG. Tool route is one model-selected calculator invocation, not a multi-turn agent. Model startup excluded. No monetary or general production claims.")
    if args.mode == "model":
        u = urlparse(args.url)
        if u.scheme != "http" or u.hostname not in ("127.0.0.1", "localhost", "::1") or u.username or u.password:
            p.error("model mode requires trusted loopback HTTP")
        for route in args.arms:
            report["model_arms"][route] = arm(args, tasks, route)
    if args.output:
        with open(args.output, "w", encoding="utf-8") as f:
            json.dump(report, f, indent=2, sort_keys=True)
            f.write("\n")
    print(json.dumps({k:v for k,v in report.items() if k not in ("model_arms","model_subset")}))
    for k,v in report["model_arms"].items():
        print(k,json.dumps({a:b for a,b in v.items() if a!="rows"}))


if __name__ == "__main__":
    main()
