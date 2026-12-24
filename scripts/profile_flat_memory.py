"""Linux RSS snapshots for the Phase 2 binaries, separate from timed runs."""

import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile


def rss(pid):
    with open(f"/proc/{pid}/status", encoding="ascii") as f:
        return {line.split(":")[0]: int(line.split()[1]) for line in f
                if line.startswith(("VmRSS:", "VmHWM:"))}


def profile(binary, engine):
    with tempfile.TemporaryDirectory() as work:
        cmd = ["stdbuf", "-oL", str(binary.resolve()), engine, "100000", "200", "0", work]
        env = dict(os.environ, OMP_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1", MKL_NUM_THREADS="1")
        with subprocess.Popen(cmd, stdout=subprocess.PIPE, env=env) as proc:
            samples = []
            for line in proc.stdout:
                if len(line.split()) != 11:
                    raise ValueError("invalid Phase 2 row")
                samples.append(rss(proc.pid) if len(samples) in (0, 99) else None)
            if proc.wait() or len(samples) != 200:
                raise RuntimeError("incomplete Phase 2 run")
    return {"first_query_kib": samples[0], "query_100_kib": samples[99]}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("parent", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    print(json.dumps({"parent": profile(args.parent, "moolbase"),
                      "candidate": profile(args.candidate, "moolbase"),
                      "faiss": profile(args.candidate, "faiss")}, indent=2))
