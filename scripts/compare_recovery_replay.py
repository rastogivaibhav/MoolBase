"""Replay the same 100K WAL on four Release binaries, rotating process order."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile


def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("store", type=Path, help="Unopened seed 4200 writer output")
    parser.add_argument("binaries", nargs=4, type=Path, help="Baseline followed by steps 1–3")
    args = parser.parse_args()
    labels = ["baseline", "step1", "step2", "step3"]
    engines = dict(zip(labels, args.binaries))
    wal = args.store / "graphene.wal"
    checksum = digest(wal)
    times = {name: [] for name in labels}
    for offset in range(len(labels)):
        for name in labels[offset:] + labels[:offset]:
            with tempfile.TemporaryDirectory(dir=args.store.parent) as work:
                db = Path(work) / "db"
                shutil.copytree(args.store, db)
                if digest(db / wal.name) != checksum:
                    raise ValueError("WAL copy mismatch")
                cmd = [engines[name].resolve(), "moolbase", db, "100000", "4200", "recover"]
                result = json.loads(subprocess.check_output(cmd))
                if result["verified_ids"] != 101000:
                    raise ValueError("incomplete verification")
                times[name].append(result["ready_ms"])
    print(json.dumps({
        "wal_sha256": checksum,
        "binary_sha256": {name: digest(path) for name, path in engines.items()},
        "ready_ms": times,
        "median_ms": {name: statistics.median(values) for name, values in times.items()},
    }, indent=2))


if __name__ == "__main__":
    main()
