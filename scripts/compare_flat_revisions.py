"""Compare two Phase 2 executables in both orders for each 100K query set."""

import argparse
import json
from pathlib import Path
import statistics
import tempfile

from run_faiss_baseline import measure, summarize


def compare(parent, candidate):
    binaries = {"parent": parent.resolve(), "candidate": candidate.resolve()}
    results = []
    with tempfile.TemporaryDirectory() as work:
        for i in range(10):
            order = list(binaries)[::(-1 if i % 2 else 1)]
            spec = dict(count=100000, queries=200, offset=(i % 5) * 200)
            item = dict(order=order, **spec)
            expected = None
            for name in order:
                rows, peak = measure(binaries[name], "moolbase", spec, work)
                ids = [row[1:] for row in rows]
                if expected is not None and ids != expected:
                    raise ValueError(f"ordered top ten changed at offset {spec['offset']}")
                expected = ids
                # Check equivalence here. The market comparison measures
                # actual recall against the independent scalar reference.
                metrics = summarize(rows, peak, rows)
                item[name] = {k: v for k, v in metrics.items() if "recall" not in k}
            item["identical_ordered_top10"] = len(expected)
            results.append(item)
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("parent", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    pairs = compare(args.parent, args.candidate)
    args.output.write_text(json.dumps(pairs, indent=2) + "\n", encoding="utf-8")
    for revision in ("parent", "candidate"):
        for key in pairs[0][revision]:
            print(revision, key, statistics.median(pair[revision][key] for pair in pairs))
