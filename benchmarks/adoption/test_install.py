import unittest

from consumer import render
from install import BASE, COMMANDS, FILES, validate


class InstallationTests(unittest.TestCase):
    def test_recipe(self):
        urls = [BASE + name for name in FILES]
        validate(dict(downloads=urls, commands=COMMANDS))
        for downloads, commands in [(urls[:-1], COMMANDS), (urls, COMMANDS[1:]),
                                    (urls, COMMANDS + ["echo extra"])]:
            with self.assertRaises(ValueError):
                validate(dict(downloads=downloads, commands=commands))

    def test_selection(self):
        keys = dict(decision="status", selection="answer", options="targets",
                    identifier="id", label="content")
        state = dict(answer=0, status="open", targets=[])
        self.assertEqual(render(state, keys), ("open", None))
        state.update(answer=1, status="resolved")
        with self.assertRaises(ValueError):
            render(state, keys)
        state["targets"] = [dict(id=1, content="example")]
        self.assertEqual(render(state, keys), ("resolved", "example"))
        state["targets"] *= 2
        with self.assertRaises(ValueError):
            render(state, keys)
