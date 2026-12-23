"""Shared reader benchmark. Only evidence and job IDs cross the driver boundary."""
from itertools import combinations
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from induction_data import DATA
from induction_tables import require


def fixture(n):
    source = json.loads(DATA.read_text(encoding="utf8"))["2013"]
    jobs, labels, edges = [], [], []
    for x, k, value, label, denial in source[:4]:
        edges.extend([(x, "p4", k), (k, "p9", value), (x, "p2", label), (x, "p7", denial)])
    for i in range(n):
        # Cap distinct test keys at 116. Later jobs reuse an existing mapping.
        j = i % 116
        x, k, value, label, _ = source[4 + j % 26]
        job, key = x + "j" + str(i), k + "k" + str(j)
        jobs.append(job)
        labels.append(label)
        edges.append((job, "p4", key))
        if i == j:
            edges.append((key, "p9", value))
    require(len(edges) == 16 + n + min(n, 116), "evidence size")
    return jobs, edges, labels


def run(driver, n, clients, requests, mode):
    jobs, edges, labels = fixture(n)
    payload = f"{mode} {clients} {requests} {n}\n" + " ".join(jobs) + "\n"
    payload += "".join(" ".join(edge) + "\n" for edge in edges)
    with tempfile.TemporaryDirectory() as root:
        path = Path(root) / "db"
        lines = subprocess.check_output([driver, str(path)], input=payload,
                                        text=True, timeout=180).splitlines()
        size = sum(p.stat().st_size for p in path.rglob("*") if p.is_file())
    if n == 125:
        require(lines == ["exhausted"], "boundary")
        return dict(jobs=n, edges=len(edges), state="exhausted")
    expected = "".join("C" if a == b else "S" for a, b in combinations(labels, 2))
    require(lines[0] == expected and size > 0, "routing disagreement")
    rate, p50, p95, p99, cpu, rss = map(float, lines[1].split())
    require(rate > 0 and 0 <= p50 <= p95 <= p99, "invalid timings")
    return dict(jobs=n, edges=len(edges), mode=mode, clients=clients, requests=requests,
                pairs=len(expected), batches_per_second=rate, p50_us=p50, p95_us=p95,
                p99_us=p99, bytes=size, peak_kib=rss or None,
                cpu_s_per_batch=cpu if sys.platform == "linux" else None)


def main(driver, full):
    for n in ((8, 26, 104, 124) if full else (8, 124)):
        for clients in ((1, 2, 4, 8) if full else (2,)):
            for mode in ("fresh", "cached", "reuse"):
                print(json.dumps(run(driver, n, clients, 128 if full else 4, mode)), flush=True)
    print(json.dumps(run(driver, 125, 1, 1, "fresh")))


if __name__ == "__main__":
    require(len(sys.argv) == 2 or sys.argv[2:] == ["--full"], "unexpected arguments")
    main(sys.argv[1], len(sys.argv) == 3)
