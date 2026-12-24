"""Revalidate one complete trial file. Keep failed parses distinct from misses."""
import argparse
from collections import Counter
import json
from pathlib import Path

from selection import score


def summarize(rows):
    expected = {(group, i) for group, n in (("fit", 8), ("control", 4)) for i in range(n)}
    if (len(rows) != len(expected) or {(r["group"], r["index"]) for r in rows} != expected
            or len({(r["agent"], r["search"]) for r in rows}) != 1):
        raise ValueError("Expected one complete twelve-task arm")
    counts = {"fit": Counter(), "control": Counter()}
    for row in rows:
        c = counts[row["group"]]
        c["total"] += 1
        c["search_evidenced"] += int(row["usage"].get("web_search_requests", 0) > 0)
        try:
            c.update(score(row["answer"]))
        except (ValueError, TypeError, KeyError):
            c["invalid"] += 1
    return counts


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("paths", type=Path, nargs="+")
    for path in parser.parse_args().paths:
        data = [json.loads(line) for line in path.read_text(encoding="utf8").splitlines()]
        print(path.name, json.dumps(summarize(data)))
