"""P9. The information used here was obtained free of charge from and is copyrighted by Retrosheet.  Interested parties may contact Retrosheet at "www.retrosheet.org"."""
from itertools import combinations
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from induction_corroboration import fixtures, evidence
from induction_tables import require


def run(driver, clients, burst, changes, mode):
    current, _, _ = fixtures()
    subjects = current[4:]
    key = subjects[0][1]
    payload = f"{mode} {clients} {burst} {changes} {key}\n"
    payload += " ".join(row[0] for row in subjects) + "\n"
    payload += "".join(" ".join(r) + "\n" for r in evidence("current"))
    with tempfile.TemporaryDirectory() as tmp:
        full, retired, summary = subprocess.check_output(
            [driver, str(Path(tmp) / "db")], text=True, input=payload, timeout=300).splitlines()
    pairs = list(combinations(subjects, 2))
    require(full == "".join("C" if x[3] == y[3] else "S" for x, y in pairs), "current")
    require(retired == "".join("D" if key in (x[1], y[1]) else action
                               for (x, y), action in zip(pairs, full)), "retired")
    fields = summary.split()
    attempts, misses, overlaps, deferred = map(int, fields[:4])
    require(attempts == clients * changes * (burst + 1) and misses <= overlaps, "accounting")
    require(deferred >= 25 * clients * (changes // 2), "missing deferrals")
    stats = dict(mode=mode, readers=clients, burst=burst, changes=changes, attempts=attempts,
                 misses=misses, overlaps=overlaps, deferred_pairs=deferred,
                 valid_batches_s=float(fields[4]))
    require(len(fields) == 14, "metrics")
    for i, metric in enumerate(("read", "write", "post_commit")):
        for j, p in enumerate((50, 95, 99)):
            stats[f"{metric}_p{p}_us"] = float(fields[5 + 3*i + j])
    return stats


def main(driver, full):
    for clients in ((1, 4, 8) if full else (2,)):
        for burst in ((1, 8) if full else (2,)):
            for mode in ("fresh", "reuse"):
                print(json.dumps(run(driver, clients, burst, 32 if full else 4, mode)), flush=True)


if __name__ == "__main__":
    require(len(sys.argv) == 2 or sys.argv[2:] == ["--full"], "unexpected arguments")
    main(sys.argv[1], len(sys.argv) == 3)
