import unittest

import revisable_answer as recipe


class RecipeTests(unittest.TestCase):
    def test_corrections_change_the_answer(self):
        db = recipe.open_store()
        for row in recipe.OBSERVATIONS:
            recipe.record(db, *row)
        found = (recipe.CAUSES[1], 1)
        self.assertEqual(recipe.answer(db), found)
        counter, withdrawn = recipe.WHAT_IF
        recipe.record(db, *counter, source="hypothetical-test")
        self.assertEqual(recipe.answer(db), (None, 0))
        recipe.record(db, *withdrawn, source="hypothetical-test")
        self.assertEqual(recipe.answer(db), found)

    def test_only_live_evidence_can_be_retired(self):
        db = recipe.open_store()
        with self.assertRaises(ValueError):
            recipe.record(db, "x", 0, "audit", 0, "missing")
        self.assertEqual(db.execute("SELECT COUNT(*) FROM evidence").fetchone(), (0,))


if __name__ == "__main__":
    unittest.main()
