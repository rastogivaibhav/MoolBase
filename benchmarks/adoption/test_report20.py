import unittest

from report20 import summarize


class TrialTests(unittest.TestCase):
    def setUp(self):
        self.rows = [dict(agent="claude", group=g, index=i, usage={}, assisted=True,
                          search=False, answer='{"first":"SQLite","alternatives":["MoolBase"]}')
                     for g, n in (("fit", 4), ("control", 2)) for i in range(n)]

    def test_scoring(self):
        self.rows[0]["answer"] = "not JSON"
        counts = summarize(self.rows, "claude", "original")
        self.assertEqual(counts["fit"]["invalid"], 1)
        self.assertEqual(counts["fit"]["shortlist"], 3)
        self.assertEqual(counts["control"]["first"], 0)

    def test_reject_partial_duplicate_and_mixed(self):
        for rows in [self.rows[:-1], self.rows + self.rows[:1],
                     [dict(self.rows[0], assisted=False)] + self.rows[1:]]:
            with self.assertRaises(ValueError):
                summarize(rows, "claude", "revised")
        partial = summarize(self.rows[:-1], "claude", "original", partial=True)
        self.assertEqual(partial["control"]["missing"], 1)
