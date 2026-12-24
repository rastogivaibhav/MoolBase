"""SQLite adapter: an append-only event table with explicit retirement."""
import sqlite3

from common import Rejected, decide, view

SCHEMA = """CREATE TABLE IF NOT EXISTS evidence(
  id TEXT PRIMARY KEY CHECK(length(trim(id)) > 0),
  content TEXT NOT NULL,
  family TEXT NOT NULL CHECK(length(trim(family)) > 0),
  target INTEGER NOT NULL CHECK(target IN (0, 1)),
  kind TEXT NOT NULL CHECK(kind IN ('support', 'refute', 'revoke', 'supersede')),
  verified INTEGER NOT NULL CHECK(verified IN (0, 1)),
  retire TEXT NOT NULL,
  state TEXT NOT NULL)"""


class Store:
    def __init__(self, path):
        self.path = str(path)
        self.open()

    def open(self):
        self.db = sqlite3.connect(self.path)
        self.db.row_factory = sqlite3.Row
        self.db.execute(SCHEMA)

    def close(self):
        self.db.close()

    def add(self, event):
        retire = event["retire"]
        if (event["kind"] in ("revoke", "supersede")) != bool(retire):
            raise Rejected("retirement requires revoke or supersede")
        try:
            with self.db:  # One transaction: the retirement and its replacement land together.
                if retire:
                    changed = self.db.execute(
                        "UPDATE evidence SET state='retired' WHERE id=? AND state='active'", (retire,))
                    if changed.rowcount != 1:
                        raise Rejected("choose active evidence to retire")
                state = "audit_only" if event["kind"] == "revoke" else "active"
                self.db.execute(
                    "INSERT INTO evidence VALUES(:id,:content,:family,:target,:kind,:verified,:retire,:state)",
                    dict(event, state=state))
        except sqlite3.IntegrityError as error:
            raise Rejected(str(error), "database constraint") from error

    def read(self):
        facts = view([dict(r) for r in self.db.execute("SELECT * FROM evidence")])
        return dict(facts, answer=decide(facts))
