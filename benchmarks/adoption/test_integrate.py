import unittest

from integrate import disallowed, extract, wsl_path


class IntegrationHarnessTests(unittest.TestCase):
    def test_code_block_and_imports(self):
        code = extract("Here:\n```python\nimport json\nimport socket\nprint(1)\n```\nDone")
        self.assertEqual(code, "import json\nimport socket\nprint(1)\n")
        self.assertEqual(disallowed(code), ["socket"])
        self.assertEqual(disallowed("from os import path\nimport json.decoder"), [])

    def test_windows_path(self):
        self.assertEqual(wsl_path("C:/Users/x/a.py"), "/mnt/c/Users/x/a.py")
