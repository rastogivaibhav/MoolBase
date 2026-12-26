"""Recompute P21 counts from raw responses, separating mentions from valid rankings."""
from collections import Counter
import json
from pathlib import Path

from selection import score
from summarize import first_choices

ROOT = Path(__file__).parent
RESULTS = ROOT / 'results/p21'


def tally(rows, client, arm):
    tasks = "frozen.json" if arm == "frozen" else "holdout21.json"
    prompts = json.loads((ROOT / tasks).read_text(encoding="utf8"))
    remaining = {(group, i) for group, items in prompts.items() for i in range(len(items))}
    assisted = arm in ("baseline", "assisted")
    groups = {g: Counter() for g in prompts}
    for row in rows:
        if (row["agent"], row["search"], row["assisted"]) != (client, not assisted, assisted):
            raise ValueError("Mixed conditions")
        key = row["group"], row["index"]
        if key not in remaining:
            raise ValueError("Duplicate or unknown prompt")
        remaining.remove(key)
        counts = groups[key[0]]
        counts["total"] += 1
        counts["search"] += int(row["usage"].get("web_search_requests", 0) > 0)
        counts["mention"] += int("moolbase" in row["answer"].lower())
        try:
            counts.update(score(row["answer"]))
        except (KeyError, TypeError, ValueError):
            counts["invalid"] += 1
    if remaining:
        raise ValueError(f"Missing prompts {remaining}")
    return groups


if __name__ == "__main__":
    for arm in ("frozen", "holdout", "baseline", "assisted"):
        for client in ("claude", "codex"):
            path = RESULTS / f"{client}-{arm}.jsonl"
            rows = [json.loads(line) for line in path.read_text(encoding="utf8").splitlines()]
            print(client, arm, json.dumps(tally(rows, client, arm)), dict(first_choices(rows)))
