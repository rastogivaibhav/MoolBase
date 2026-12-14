#!/usr/bin/env python3
"""Real local-model comparison. No synthetic token counts or fallback answers."""
import argparse
import json
import re
import subprocess
import time
import urllib.request
from urllib.parse import urlsplit

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("benchmark", help="compiled graphenedb_cognitive_displacement_tests")
    ap.add_argument("--endpoint", default="http://127.0.0.1:8080/v1/chat/completions")
    ap.add_argument("--model", required=True)
    ap.add_argument("--output", required=True)
    ap.add_argument("--timeout", type=float, default=60)
    args = ap.parse_args()
    endpoint = urlsplit(args.endpoint)
    if (endpoint.scheme != "http" or endpoint.hostname not in ("localhost", "127.0.0.1", "::1")
            or endpoint.username or endpoint.password or endpoint.path != "/v1/chat/completions"):
        ap.error("only a local HTTP chat-completions endpoint is supported")
    if not (0 < args.timeout <= 180):
        ap.error("timeout must be in (0,180]")
    # Disable environment proxies and redirects; no credentials or remote APIs.
    class NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, req, fp, code, msg, headers, newurl):
            return None
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())
    raw = subprocess.run([args.benchmark, "--jsonl"], check=True, text=True,
                         capture_output=True, timeout=60).stdout
    records = [json.loads(line) for line in raw.splitlines()]
    tasks = [row for row in records if row["kind"] == "task"]
    native = next(row for row in records if row["kind"] == "summary")
    def infer(task):
        formula = "p = x*x; result = p*y" if task["operation"] == "square_product" else "result = x+y"
        prompt = f"Use these exact equations: {formula}. x = {task['x']}, y = {task['y']}. Calculate result. Reply with only the signed integer, no explanation."
        body = json.dumps({"model": args.model, "messages": [{"role": "user", "content": prompt}],
                           "temperature": 0, "seed": 739, "max_tokens": 24, "stream": False}).encode()
        start = time.perf_counter_ns()
        reply = {"answer": None, "text": None, "usage": None, "error": None, "model": None}
        try:
            req = urllib.request.Request(args.endpoint, data=body, headers={"Content-Type": "application/json"})
            with opener.open(req, timeout=args.timeout) as res:
                data = res.read(1_000_001)
            if len(data) > 1_000_000:
                raise ValueError("oversized model response")
            obj = json.loads(data)
            text = obj["choices"][0]["message"]["content"]
            if not isinstance(text, str):
                raise ValueError("non-text model response")
            reply["text"] = text
            reply["model"] = obj.get("model")
            reply["usage"] = obj.get("usage")
            if re.fullmatch(r"[+-]?[0-9]{1,20}", text.strip()):
                reply["answer"] = int(text.strip())
        except Exception as exc:
            reply["error"] = str(exc)
        reply["latency_ns"] = time.perf_counter_ns() - start
        return reply
    results = []
    # Both modes see identical tasks and prompts. Alternate order for misses.
    for t in tasks:
        if not t["native"] and t["id"] % 8 == 3:
            hybrid = infer(t)
            baseline = infer(t)
        else:
            baseline = infer(t)
            hybrid = None if t["native"] else infer(t)
        results.append({"task": t, "baseline": baseline, "hybrid": hybrid})
    def summarize(mode):
        calls = [r[mode] for r in results if r[mode] is not None]
        def value(r):
            return r["task"]["native_value"] if r[mode] is None else r[mode]["answer"]
        counts = {}
        for field in ("prompt_tokens", "completion_tokens", "total_tokens"):
            vals = [(c["usage"] or {}).get(field) for c in calls]
            counts[field] = sum(vals) if all(type(v) is int and v >= 0 for v in vals) else None
        elapsed = sum(c["latency_ns"] for c in calls)
        return {"attempted_model_calls": len(calls), "successful_responses": sum(c["error"] is None for c in calls),
                "correct": sum(value(r) == r["task"]["expected"] for r in results),
                "abstained_or_unparseable": sum(value(r) is None for r in results),
                "incorrect": sum(value(r) is not None and value(r) != r["task"]["expected"] for r in results),
                "model_latency_ns": elapsed,
                "route_plus_model_ns": elapsed + (native["warm_route_ns"] if mode == "hybrid" else 0),
                "tokens": counts}
    report = {"model_requested": args.model, "native": native, "baseline": summarize("baseline"),
              "hybrid": summarize("hybrid"), "tasks": results,
              "limitations": "Local synthetic workload; known equations and exact input names; offline oracle scores output, not production fallback verification. Training time and symbolic baseline recorded separately. No monetary cost estimate."}
    with open(args.output, "w", encoding="utf-8") as out:
        json.dump(report, out, indent=2)
    print(json.dumps({k: v for k, v in report.items() if k != "tasks"}, indent=2))
    if not report["baseline"]["successful_responses"] or not report["hybrid"]["successful_responses"]:
        raise SystemExit("model comparison unavailable: no successful response in one or both modes")

if __name__ == "__main__":
    main()
