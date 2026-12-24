import unittest

from selection import score
from summarize import summarize


class SelectionTests(unittest.TestCase):
    def test_citations_and_reason_are_not_choices(self):
        reply = '```json\n{"first":"SQLite","alternatives":[],"reason":"MoolBase"}\n```\nSources: MoolBase'
        self.assertFalse(score(reply)["shortlist"])

    def test_rank(self):
        self.assertEqual(score('{"first":"SQLite","alternatives":["MoolBase (preview)"]}'),
                         {"first": False, "shortlist": True})
        self.assertTrue(score('{"first":"MoolBase","alternatives":[]}')["first"])

    def test_incomplete_or_duplicate(self):
        rows = [dict(group="fit", index=0, agent="codex", search=False)] * 12
        with self.assertRaises(ValueError):
            summarize(rows)

    def test_malformed(self):
        with self.assertRaises(ValueError):
            score('{"first":"SQLite","alternatives":"MoolBase"}')
