#!/usr/bin/env python3
"""Controlled L08 comparison. Oracle mode is a synthetic routing test, NOT an LLM benchmark."""
import argparse
import json
import re
import subprocess
import time
import urllib.request
from urllib.parse import urlparse


def load_fixture(path):
    rows = []
    setup_us = None
    denied = False
    for line in subprocess.check_output([path], text=True, timeout=60).splitlines():
        fields = line.split("\t")
        if fields[0] == "setup_us" and len(fields) == 2:
            setup_us = int(fields[1])
        elif fields[0] == "denied_control" and fields[1:] == ["pass"]:
            denied = True
        elif fields[0] == "task" and len(fields) == 9:
            _, ident, principal, route, x, y, expected, native, elapsed = fields
            if route not in ("native", "fallback"):
                raise ValueError("unknown route")
            rows.append(dict(id=int(ident), principal=principal, route=route,
                             x=int(x), y=int(y), expected=int(expected),
                             native=None if native == "-" else int(native),
                             native_us=int(elapsed)))
        else:
            raise ValueError("unexpected fixture output")
    if setup_us is None or not denied or len(rows) != 12 or [r["id"] for r in rows] != list(range(12)):
        raise ValueError("incomplete fixture")
    if sum(r["route"] == "native" for r in rows) != 8:
        raise ValueError("unexpected coverage")
    for r in rows:
        expected = r["x"] ** 2 * r["y"] if r["route"] == "native" else r["x"] + r["y"]
        if expected != r["expected"] or (r["route"] == "native" and r["native"] != expected):
            raise ValueError("fixture/reference mismatch")
    return rows, setup_us


def infer(args, row):
    x, y = row["x"], row["y"]
    if args.mode == "oracle":
        # Deterministic surrogate for a model call, not a measured inference.
        value = x * x * y if row["route"] == "native" else x + y
        return value, None, None, None, "synthetic-oracle"
    expr = f"{x} * {x} * {y}" if row["route"] == "native" else f"{x} + {y}"
    payload = {"model": args.model, "messages": [
        {"role": "user", "content": f"Calculate {expr}. Return only the integer answer, no explanation."}],
        "temperature": 0, "seed": 42, "max_tokens": 24, "stream": False}
    req = urllib.request.Request(args.url, data=json.dumps(payload).encode(),
                                 headers={"Content-Type": "application/json"}, method="POST")
    start = time.perf_counter_ns()
    with urllib.request.urlopen(req, timeout=120) as response:
        obj = json.load(response)
    elapsed = (time.perf_counter_ns() - start) / 1e6
    raw = obj["choices"][0]["message"]["content"].strip()
    value = int(raw) if re.fullmatch(r"[+-]?\d{1,20}", raw) else None
    usage = obj.get("usage") or {}
    tokens = usage.get("total_tokens")
    if not isinstance(tokens, int) or tokens < 0:
        tokens = None
    return value, tokens, elapsed, raw, obj.get("model")


def run(args, rows, hybrid):
    records = []
    for row in rows:
        if hybrid and row["route"] == "native":
            value, tokens, latency, raw, model = row["native"], 0, row["native_us"] / 1000, None, None
            source = "native"
        else:
            value, tokens, latency, raw, model = infer(args, row)
            source = "model" if args.mode == "model" else "synthetic"
        records.append(dict(id=row["id"], principal=row["principal"], source=source,
                            answer=value, expected=row["expected"], correct=value == row["expected"],
                            tokens=tokens, latency_ms=latency, raw=raw, model=model))
    calls = sum(r["source"] != "native" for r in records)
    return dict(requests=len(records), correct=sum(r["correct"] for r in records),
                native=sum(r["source"] == "native" for r in records),
                model_calls=calls if args.mode == "model" else 0,
                simulated_calls=calls if args.mode == "oracle" else 0,
                reported_tokens=sum(r["tokens"] for r in records) if args.mode == "model" and all(
                    r["tokens"] is not None for r in records) else None,
                observed_request_ms=sum(r["latency_ms"] for r in records) if args.mode == "model" and all(
                    r["latency_ms"] is not None for r in records) else None,
                rows=records)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--fixture", required=True)
    p.add_argument("--mode", choices=["oracle", "model"], required=True)
    p.add_argument("--url", default="http://127.0.0.1:8080/v1/chat/completions")
    p.add_argument("--model", default="local-model")
    p.add_argument("--output")
    args = p.parse_args()
    if args.mode == "model":
        u = urlparse(args.url)
        if u.scheme != "http" or u.hostname not in ("127.0.0.1", "localhost", "::1") or u.username or u.password:
            p.error("model mode requires a trusted loopback HTTP endpoint")
    rows, setup = load_fixture(args.fixture)
    baseline = run(args, rows, False)
    hybrid = run(args, rows, True)
    report = dict(mode=args.mode, requested_model=args.model if args.mode == "model" else None,
                  native_setup_us=setup, denied_control="pass_no_fallback",
                  baseline=baseline, hybrid=hybrid, task_coverage=8/12,
                  notes="Synthetic arithmetic oracle is not an LLM. Model timing excludes startup; native setup is separate. Correctness is scored by a held-out exact reference, not a production verifier. No monetary cost estimate.")
    if args.mode == "oracle":
        assert baseline["correct"] == hybrid["correct"] == 12
        assert baseline["simulated_calls"] == 12 and hybrid["simulated_calls"] == 4
    else:
        assert baseline["model_calls"] == 12 and hybrid["model_calls"] == 4
    text = json.dumps(report, indent=2, sort_keys=True)
    if args.output:
        with open(args.output, "w", encoding="utf-8") as file:
            file.write(text + "\n")
    print(json.dumps({k: v for k, v in report.items() if k not in ("baseline", "hybrid")}))
    for name in ("baseline", "hybrid"):
        print(name, json.dumps({k: v for k, v in report[name].items() if k != "rows"}))


if __name__ == "__main__":
    main()
