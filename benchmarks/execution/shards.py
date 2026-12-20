"""Run independent benchmark requests and validate complete, ordered results."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile


def unique_keys(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError("duplicate JSON field")
    return obj


def encode(data):
    return json.dumps(data, sort_keys=True, allow_nan=False, separators=(",", ":")).encode()


def parse(data):
    value = json.loads(data, object_pairs_hook=unique_keys)
    encode(value)  # Also reject non-finite numbers on input.
    return value


def digest(data):
    return hashlib.sha256(encode(data)).hexdigest()


def publish(path, data):
    # Create the complete artifact before making it visible. A competing
    # worker or a previous run must never be overwritten.
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as tmp:
        name = Path(tmp.name)
        tmp.write(encode(data) + b"\n")
    try:
        os.link(name, path)
    finally:
        name.unlink()


def text(value):
    return isinstance(value, str) and bool(value.strip())


def validate(row, task, system):
    if (not isinstance(row, dict) or row.get("id") != task["id"]
            or row.get("system") != system or row.get("status") != "ok"
            or row.get("result") is None):
        raise ValueError(f"invalid or failed response for {task['id']}")
    receipt = row.get("receipt")
    if not isinstance(receipt, dict) or not all(text(receipt.get(k)) for k in
                                                ("provider", "requested_model", "model")):
        raise ValueError(f"missing provenance for {task['id']}")
    return [receipt[k] for k in ("provider", "requested_model", "model")]


def execute(args):
    tasks = [parse(line) for line in args.tasks.read_bytes().splitlines() if line.strip()]
    if not all(isinstance(t, dict) and set(t) == {"id", "input"} and text(t["id"])
               for t in tasks):
        raise ValueError("expected unique string id and input only")
    if len({t["id"] for t in tasks}) != len(tasks):
        raise ValueError("duplicate task id")
    if not 1 <= args.count <= len(tasks) or not text(args.system) or not text(args.revision):
        raise ValueError("invalid shard count, system or adapter revision")
    run = dict(schema=1, tasks_sha256=digest(tasks), system=args.system,
               revision=args.revision, count=args.count)
    root = args.directory

    def path(i):
        return root / f"shard-{i}.json"

    def read(i):
        shard = parse(path(i).read_bytes())
        if not isinstance(shard, dict) or encode(shard.get("run")) != encode(run):
            raise ValueError(f"run mismatch in shard {i}")
        rows = shard.get("rows")
        expected = tasks[i::args.count]
        if (encode(shard.get("index")) != encode(i) or not isinstance(rows, list)
                or len(rows) != len(expected) or shard.get("rows_sha256") != digest(rows)):
            raise ValueError(f"invalid shard {i}")
        for row, task in zip(rows, expected):
            validate(row, task, args.system)
        return rows

    if args.action == "run":
        if (not args.adapter or not math.isfinite(args.timeout) or args.timeout <= 0
                or args.index is not None and not 0 <= args.index < args.count):
            raise ValueError("invalid adapter, timeout or shard index")
        root.mkdir(parents=True, exist_ok=True)
        indices = range(args.count) if args.index is None else [args.index]
        for i in indices:
            if path(i).exists():
                read(i)
                continue
            rows = []
            for task in tasks[i::args.count]:
                request = dict(task, system=args.system)
                process = subprocess.run(args.adapter, input=encode(request) + b"\n",
                                         stdout=subprocess.PIPE, check=True, timeout=args.timeout)
                row = parse(process.stdout)
                validate(row, task, args.system)
                rows.append(row)
            publish(path(i), dict(run=run, index=i, rows=rows, rows_sha256=digest(rows)))
        return

    if set(root.glob("shard-*.json")) != {path(i) for i in range(args.count)}:
        raise ValueError("missing or unexpected shard files")
    ordered = [None] * len(tasks)
    hashes = []
    for i in range(args.count):
        rows = read(i)
        ordered[i::args.count] = rows
        hashes.append(digest(rows))
    provenance = validate(ordered[0], tasks[0], args.system)
    if any(validate(row, task, args.system) != provenance for row, task in zip(ordered, tasks)):
        raise ValueError("mixed provider or model provenance")
    publish(root / "merged.json", dict(run=run, rows=ordered, rows_sha256=digest(ordered),
                                       shard_hashes=hashes, provenance=provenance))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    for action in ("run", "merge"):
        sub = commands.add_parser(action)
        sub.add_argument("--tasks", type=Path, required=True)
        sub.add_argument("--directory", type=Path, required=True)
        sub.add_argument("--system", required=True)
        sub.add_argument("--revision", required=True)
        sub.add_argument("--count", type=int, required=True)
        if action == "run":
            sub.add_argument("--index", type=int)
            sub.add_argument("--timeout", type=float, default=30)
            sub.add_argument("--adapter", nargs=argparse.REMAINDER, required=True)
    try:
        execute(parser.parse_args())
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"benchmark execution failed: {exc}\n")


if __name__ == "__main__":
    main()
