import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from integrate import ROOT, disallowed, extract, wsl_path


class IntegrationHarnessTests(unittest.TestCase):
    def test_code_block_and_imports(self):
        code = extract("Here:\n```python\nimport json\nimport socket\nprint(1)\n```\nDone")
        self.assertEqual(code, "import json\nimport socket\nprint(1)\n")
        self.assertEqual(disallowed(code), ["socket"])
        self.assertEqual(disallowed("from os import path\nimport json.decoder"), [])

    def test_windows_path(self):
        self.assertEqual(wsl_path("C:/Users/x/a.py"), "/mnt/c/Users/x/a.py")


class SandboxTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("wsl"), "needs WSL")
    def test_escape_attempts_are_blocked(self):
        with tempfile.TemporaryDirectory() as tmp:
            shutil.copy(ROOT / "sandbox_probe.py", Path(tmp) / "app.py")
            binary = Path(tmp) / "fake"
            binary.write_text("x")
            out = subprocess.run(["wsl", "-d", "Ubuntu-24.04", "--", "bash", wsl_path(ROOT / "sandbox_run.sh"),
                                  wsl_path(tmp), wsl_path(binary), "python3", "app.py"],
                                 capture_output=True, encoding="utf8", timeout=60).stdout
        self.assertNotIn("ALLOWED", out)
        self.assertIn("uid 65534", out)
