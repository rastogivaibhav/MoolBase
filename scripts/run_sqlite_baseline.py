"""Linux paired benchmark. Each resumable shard owns one complete pair."""

import argparse
import hashlib
import json
import platform
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SHARDS = ROOT / "benchmarks/execution/shards.py"


def measure(exe, engine, count, seed, parent):
    result = {}
    with tempfile.TemporaryDirectory(dir=parent) as work:
        db = Path(work) / "db"
        for phase in ("write", "recover"):
            stats = Path(work) / "stats"
            cmd = ["/usr/bin/time", "-f", "%U %S %M", "-o", stats,
                   exe, engine, db, str(count), str(seed), phase]
            run = subprocess.run(cmd, check=True, stdout=subprocess.PIPE)
            result.update(json.loads(run.stdout))
            user, kernel, peak = stats.read_text().split()
            result[phase + "_cpu_s"] = round(float(user) + float(kernel), 3)
            result[phase + "_peak_kib"] = int(peak)
            if phase == "write":
                result["pre_recovery_bytes"] = sum(
                    p.stat().st_size for p in db.rglob("*") if p.is_file())
    return result


def adapter(exe, parent):
    request = json.load(sys.stdin)
    spec = request["input"]
    pair = {}
    for engine in spec["order"]:
        print(request["id"], engine, flush=True, file=sys.stderr)
        pair[engine] = measure(exe, engine, spec["count"], spec["seed"], parent)
    print(json.dumps(dict(id=request["id"], system=request["system"], status="ok",
                          result=pair, receipt=dict(provider="local", requested_model="embedded",
                                                    model="embedded", **spec))))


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
    root.mkdir(parents=True, exist_ok=True)
    tasks = root / "tasks.jsonl"
    engines = ["sqlite", "moolbase"]
    repeats, count = (1, 1000) if args.smoke else (5, 100000)
    cases = [dict(id=f"pair-{i}", input=dict(order=engines[::(-1 if i % 2 else 1)],
                                           count=count, seed=4200 + i)) for i in range(repeats)]
    data = "".join(json.dumps(case) + "\n" for case in cases)
    if tasks.exists() and tasks.read_text() != data:
        raise ValueError("different workload, use a new directory")
    tasks.write_text(data)
    revision = hashlib.sha256(exe.read_bytes() + Path(__file__).read_bytes()
                              + SHARDS.read_bytes()).hexdigest()
    base = [sys.executable, SHARDS]
    common = ["--tasks", tasks, "--directory", root, "--count", str(repeats),
              "--system", "sqlite-moolbase", "--revision", revision]
    subprocess.run(base + ["run", *common, "--timeout", "1800", "--adapter",
                           sys.executable, Path(__file__).resolve(), exe, root, "--adapter"], check=True)
    subprocess.run(base + ["merge", *common], check=True)
    rows = json.loads((root / "merged.json").read_bytes())["rows"]
    print(platform.platform())
    for engine in engines:
        runs = [row["result"][engine] for row in rows]
        for key, value in runs[0].items():
            if isinstance(value, dict):
                print(engine, key, {k: statistics.median(r[key][k] for r in runs) for k in value})
            else:
                print(engine, key, statistics.median(r[key] for r in runs))


if __name__ == "__main__":
    main()
