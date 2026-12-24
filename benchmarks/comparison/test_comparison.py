"""Standard-library checks. MoolBase and Graphiti are exercised by run.py, which records them."""
from pathlib import Path
import tempfile
import unittest

import common
from moolbase_arm import facts
from run import MOOLBASE_ERRORS, failures, mismatches, negative_cases, rejected_as_expected
from sqlite_arm import Store


class ComparisonTests(unittest.TestCase):
    def store(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        store = Store(Path(directory.name) / "s.db")
        self.addCleanup(lambda: store.close())
        return store

    def test_sqlite_matches_the_event_log_and_survives_reopen(self):
        for scenario in common.scenarios():
            store, steps = self.store(), []
            for event in scenario["events"]:
                store.add(event)
                steps.append(store.read())
            store.close()
            store.open()
            self.assertEqual(mismatches(steps, common.expected(scenario["events"])), [])
            self.assertEqual(store.read(), steps[-1])
            self.assertEqual(steps[-1]["answer"], common.INTENDED)

    def test_sqlite_rejects_bad_events_without_writing(self):
        cases, _ = negative_cases(common.scenarios()[0]["events"])
        for name, setup, bad in cases:
            with self.subTest(name):
                store = self.store()
                for event in setup:
                    store.add(event)
                before = store.read()
                with self.assertRaises(common.Rejected):
                    store.add(bad)
                self.assertEqual(store.read(), before)

    def test_mismatch_is_reported(self):
        events = common.scenarios()[0]["events"][:2]
        truth = common.expected(events)
        broken = [dict(truth[0]), dict(truth[1], support=[2, 0])]
        self.assertEqual([m["fact"] for m in mismatches(broken, truth)], ["support"])
        self.assertTrue(mismatches(truth[:1], truth))

    def test_policy_opens_on_a_tie_and_drops_refuted(self):
        self.assertEqual(common.decide({"verified": [2, 2], "refuted": [False, False]}), 0)
        self.assertEqual(common.decide({"verified": [3, 1], "refuted": [True, False]}), 2)
        self.assertEqual(common.decide({"verified": [0, 0], "refuted": [False, False]}), 0)

    def test_a_crash_is_not_a_rejection_and_failures_are_reported(self):
        cases, _ = negative_cases(common.scenarios()[0]["events"])
        self.assertEqual({c[0] for c in cases}, set(MOOLBASE_ERRORS))
        self.assertFalse(rejected_as_expected("duplicate event id", 127, "cannot open shared object"))
        report = {"arms": {"a": {"scenarios": {"s": {"runs": [{"failed": "boom"}]}},
                                 "negative": [{"case": "c", "rejected": False}, {"case": "p", "passed": True}]}}}
        self.assertEqual(failures(report), ["a s run 0", "a c"])

    def test_engine_output_mapping(self):
        state = {"targets": [{"id": 1, "families": 0}, {"id": 2, "families": 1}], "answer": 2,
                 "status": "resolved", "evidence": [{"id": "a", "target": 2, "family": "f",
                 "kind": "support", "state": "active", "verified": True}]}
        self.assertEqual((facts(state)["answer"], facts(state)["support"]), (2, [0, 1]))


if __name__ == "__main__":
    unittest.main()
