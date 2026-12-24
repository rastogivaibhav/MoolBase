#!/usr/bin/env python3
"""Keep an answer revisable with SQLite alone: retire evidence, count sources, keep history.

The observations are a manual mapping of Cloudflare's public report on its 18 November 2025
outage (https://blog.cloudflare.com/18-november-2025-outage/), written after the cause was known.
No database here reads the report or checks a source. Standard library only.
"""
import sqlite3

CAUSES = ("External attack", "Bot Management configuration failure")
REPORT = "cloudflare-report"  # Every observation comes from this one source.

OBSERVATIONS = [  # id, cause, stance, verified, retires
    ("attack-suspicion", 0, "for", 0, None),
    ("status-page-clue", 0, "for", 0, None),
    ("config-focus", 1, "for", 1, None),
    ("config-fault", 1, "for", 1, None),
    ("restore-test", 1, "for", 1, None),
    ("reject-attack", 0, "against", 1, None),
    ("retire-suspicion", 0, "audit", 0, "attack-suspicion"),
    ("retire-status-clue", 0, "audit", 0, "status-page-clue"),
]

# Invented to show the answer changing. Neither record is in Cloudflare's report.
WHAT_IF = [
    ("what-if-counter-test", 1, "against", 1, None),  # A verified test contradicts the finding.
    ("what-if-test-withdrawn", 1, "audit", 0, "what-if-counter-test"),  # That test was misconfigured.
]


def open_store(path=":memory:"):
    db = sqlite3.connect(path)
    db.execute("""CREATE TABLE IF NOT EXISTS evidence(
        id TEXT PRIMARY KEY, cause INTEGER NOT NULL CHECK(cause IN (0, 1)),
        stance TEXT NOT NULL CHECK(stance IN ('for', 'against', 'audit')),
        source TEXT NOT NULL, verified INTEGER NOT NULL, retired_by TEXT)""")
    return db


def record(db, identifier, cause, stance, verified, retires, source=REPORT):
    with db:  # The retirement and the new row are one transaction.
        db.execute("INSERT INTO evidence VALUES(?,?,?,?,?,NULL)",
                   (identifier, cause, stance, source, verified))
        if retires:
            changed = db.execute("UPDATE evidence SET retired_by=? WHERE id=? AND retired_by IS NULL",
                                 (identifier, retires))
            if changed.rowcount != 1:
                raise ValueError("Only live evidence can be retired")


def answer(db):
    """One simple policy: drop causes with verified evidence against, then count distinct sources."""
    sources = dict(db.execute("""SELECT cause, COUNT(DISTINCT source) FROM evidence
        WHERE stance='for' AND verified=1 AND retired_by IS NULL AND cause NOT IN
          (SELECT cause FROM evidence WHERE stance='against' AND verified=1 AND retired_by IS NULL)
        GROUP BY cause"""))
    best = max(sources.values(), default=0)
    leaders = [cause for cause, n in sources.items() if n == best]
    if len(leaders) != 1:
        return None, 0
    return CAUSES[leaders[0]], best


if __name__ == "__main__":
    db = open_store()
    for title, rows, source in (("From the report", OBSERVATIONS, REPORT),
                                ("What if (invented)", WHAT_IF, "hypothetical-test")):
        print(f"{title}:")
        for row in rows:
            record(db, *row, source=source)
            name, independent = answer(db)
            print(f"  {row[0]:<22} -> {name or 'open'} (independent sources: {independent})")
    history = db.execute("SELECT id, retired_by FROM evidence WHERE retired_by IS NOT NULL").fetchall()
    print("Retired, still on record:", history)
