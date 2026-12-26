"""Summarize all arms separately and reject missing, duplicated or mixed tasks."""
from collections import Counter
import json
from pathlib import Path

from selection import score
from summarize import first_choices

ROOT = Path(__file__).parent
ARMS = ("blind", "search", "unseen", "repeat", "original", "revised",
        # Claude only: search arms rerun with searches counted from tool events.
        "search-verified", "unseen-verified", "repeat-verified",
        # Prompts committed before any trial.
        "frozen-blind", "frozen-search", "frozen-search-post")


def summarize(rows, agent, arm, partial=False):
    arm = arm.removesuffix("-verified")
    tasks = ("frozen.json" if arm.startswith("frozen") else
             "tasks.json" if arm in ("blind", "search") else "unseen.json")
    prompts = json.loads((ROOT / tasks).read_text(encoding="utf8"))
    expected = {(g, i) for g, values in prompts.items() for i in range(len(values))}
    counts = {g: Counter() for g in prompts}
    for row in rows:
        if (agent != row["agent"] or row["search"] != (arm in ("search", "unseen", "repeat", "frozen-search", "frozen-search-post"))
                or row.get("assisted", False) != (arm in ("original", "revised"))):
            raise ValueError("Mixed conditions")
        key = row["group"], row["index"]
        if key not in expected:
            raise ValueError("Duplicate or unknown task")
        expected.remove(key)
        c = counts[key[0]]
        c["total"] += 1
        c["search_evidenced"] += int(row["usage"].get("web_search_requests", 0) > 0)
        try:
            c.update(score(row["answer"]))
        except (ValueError, TypeError, KeyError):
            c["invalid"] += 1
    if expected and not partial:
        raise ValueError(f"Incomplete {agent} {arm}: {expected}")
    for group, _ in expected:
        counts[group]["missing"] += 1
    return counts


def rows_for(agent, arm, root=ROOT / "results" / "p20"):
    path = root / f"{agent}-{arm}.jsonl"
    return [json.loads(line) for line in path.read_text(encoding="utf8").splitlines()]


if __name__ == "__main__":
    for arm in ARMS:
        for agent in ("codex", "claude"):
            if not (ROOT / "results" / "p20" / f"{agent}-{arm}.jsonl").exists():
                continue
            rows = rows_for(agent, arm)
            counts = summarize(rows, agent, arm, partial=True)
            print(agent, arm, json.dumps(counts), "first choices", dict(first_choices(rows).most_common()))
