"""Linux paired benchmark. Each resumable shard owns one complete pair."""

import argparse
import hashlib
import json
import os
import platform
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHARDS = ROOT / "benchmarks/execution/shards.py"


def measure(exe, engine, spec, parent):
    with tempfile.TemporaryDirectory(dir=parent) as work:
        stats = Path(work) / "stats"
        cmd = ["/usr/bin/time", "-f", "%M", "-o", stats, exe, engine,
               str(spec["count"]), str(spec["queries"]), str(spec["offset"]), Path(work) / "db"]
        env = dict(os.environ, OMP_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1", MKL_NUM_THREADS="1")
        run = subprocess.run(cmd, check=True, stdout=subprocess.PIPE, env=env)
        rows = [list(map(int, line.split())) for line in run.stdout.splitlines()]
        if len(rows) != spec["queries"]:
            raise ValueError("incomplete queries")
        for row in rows:
            ids = row[1:]
            if len(ids) != 10 or len(set(ids)) != 10 or min(ids) < 0 or max(ids) >= spec["count"]:
                raise ValueError(f"{engine} returned invalid neighbors")
        return rows, int(stats.read_text())


def summarize(rows, peak, truth):
    times = sorted(row[0] / 1e6 for row in rows)
    if len(rows) != len(truth) or not times or times[0] <= 0:
        raise ValueError("invalid timing or query count")
    hits = [len(set(a[1:]).intersection(b[1:])) for a, b in zip(rows, truth)]
    metrics = {f"p{p}_ms": times[(len(times) - 1) * p // 100] for p in (50, 95, 99)}
    return dict(metrics, qps=1000 / statistics.mean(times), peak_kib=peak,
                recall_at_10=sum(hits) / (10 * len(hits)), worst_recall=min(hits) / 10)


def adapter(exe, parent):
    request = json.load(sys.stdin)
    spec = request["input"]
    truth, _ = measure(exe, "reference", spec, parent)
    pair = {}
    for engine in spec["order"]:
        print(request["id"], engine, flush=True, file=sys.stderr)
        rows, peak = measure(exe, engine, spec, parent)
        pair[engine] = summarize(rows, peak, truth)
    receipt = dict(provider="local", requested_model="exact-cosine", model="exact-cosine", **spec)
    print(json.dumps(dict(id=request["id"], system=request["system"], status="ok",
                          result=pair, receipt=receipt)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--smoke", action="store_true")
    parser.add_argument("--adapter", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    exe, root = args.binary.resolve(), args.directory.resolve()
    if args.adapter:
        adapter(exe, root)
        return
    run_pairs(exe, root, args.smoke, "faiss", Path(__file__).resolve())


def run_pairs(exe, root, smoke, competitor, driver, extra=()):
    root.mkdir(parents=True, exist_ok=True)
    tasks = root / "tasks.jsonl"
    engines = [competitor, "moolbase"]
    repeats, count = (1, 1000) if smoke else (5, 100000)
    queries = 10 if smoke else 200
    cases = [dict(id=f"pair-{i}", input=dict(order=engines[::(-1 if i % 2 else 1)],
                                           count=count, queries=queries, offset=i * queries)) for i in range(repeats)]
    data = "".join(json.dumps(case) + "\n" for case in cases)
    if tasks.exists() and tasks.read_text() != data:
        raise ValueError("different workload, use a new directory")
    tasks.write_text(data)
    digest = hashlib.sha256(exe.read_bytes() + Path(__file__).read_bytes() + SHARDS.read_bytes())
    if driver != Path(__file__).resolve():
        digest.update(driver.read_bytes())
    for path in extra:
        digest.update(path.read_bytes())
    revision = digest.hexdigest()
    base = [sys.executable, SHARDS]
    common = ["--tasks", tasks, "--directory", root, "--count", str(repeats),
              "--system", competitor + "-moolbase", "--revision", revision]
    subprocess.run(base + ["run", *common, "--timeout", "1800", "--adapter",
                           sys.executable, driver, exe, root, *extra, "--adapter"], check=True)
    subprocess.run(base + ["merge", *common], check=True)
    rows = json.loads((root / "merged.json").read_bytes())["rows"]
    print(platform.platform())
    for engine in rows[0]["result"]:
        runs = [row["result"][engine] for row in rows]
        for key in runs[0]:
            print(engine, key, statistics.median(r[key] for r in runs))


if __name__ == "__main__":
    main()
