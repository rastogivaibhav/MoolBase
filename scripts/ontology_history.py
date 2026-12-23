"""Rebuild the frozen Git ancestry oracle from an unshallow checkout."""
import subprocess
import sys
from pathlib import Path

PIN = "c14b9357c62652cb27526802028e163ffcbefd6c"


def git(*args):
    return subprocess.check_output(
        ["git", "--no-replace-objects", *args], text=True).splitlines()


def generate():
    if git("rev-parse", "--is-shallow-repository") != ["false"]:
        raise RuntimeError("full history required")
    rows = git("rev-list", "--topo-order", "--parents", "--max-count=36", PIN)
    commits = [row.split()[0] for row in rows]
    if len(set(commits)) != 36:
        raise RuntimeError("incomplete history")
    for i, row in enumerate(rows):
        commit, *parents = row.split()
        start = i // 12 * 12
        block = commits[start:start + 12]
        # The oracle uses Git's full reachability, independently of the
        # restricted parent edges fed to the worker.
        ancestors = set(git("rev-list", commit)) - {commit}
        direct = "".join("1" if c in parents else "0" for c in block)
        truth = "".join("1" if c in ancestors else "0" for c in block)
        yield f"{commit} {direct} {truth}\n"


if __name__ == "__main__":
    fixture = Path(__file__).resolve().parents[1] / "bench" / "ontology_history.txt"
    data = "".join(generate())
    if sys.argv[1:] == ["--write"]:
        fixture.write_bytes(data.encode("ascii"))
    elif sys.argv[1:] or data != fixture.read_text(encoding="ascii"):
        raise SystemExit("oracle changed or invalid arguments")
    else:
        print("36 commits verified against Git")
