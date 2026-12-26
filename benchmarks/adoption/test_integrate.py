import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from integrate import ROOT, disallowed, extract, infrastructure_failure, wsl_path


class IntegrationHarnessTests(unittest.TestCase):
    def test_code_block_and_imports(self):
        code = extract("Here:\n```python\nimport json\nimport socket\nprint(1)\n```\nDone")
        self.assertEqual(code, "import json\nimport socket\nprint(1)\n")
        self.assertEqual(disallowed(code), ["socket"])
        self.assertEqual(disallowed("from os import path\nimport json.decoder"), [])

    def test_windows_path(self):
        self.assertEqual(wsl_path("C:/Users/x/a.py"), "/mnt/c/Users/x/a.py")
        self.assertEqual(wsl_path(Path(r"D:\data files\old\..\a.py")), "/mnt/d/data files/a.py")


class InfrastructureTests(unittest.TestCase):
    def test_wsl_errors_are_not_agent_failures(self):
        self.assertTrue(infrastructure_failure(4294967295, ["C\x00a\x00t\x00"]))
        self.assertFalse(infrastructure_failure(1, ["Traceback"]))
        self.assertFalse(infrastructure_failure(0, ["resolved | x"]))


class SandboxTests(unittest.TestCase):
    @unittest.skipUnless(shutil.which("wsl"), "needs WSL")
    def test_escape_attempts_are_blocked(self):
        exe = Path(os.environ.get("SystemRoot", "C:/Windows")) / "System32/whoami.exe"
        with tempfile.TemporaryDirectory() as tmp:
            shutil.copy(ROOT / "sandbox_probe.py", Path(tmp) / "app.py")
            if exe.exists():
                shutil.copy(exe, Path(tmp) / "probe.exe")
            binary = Path(tmp) / "fake"
            binary.write_text("x")
            out = subprocess.run(["wsl", "-d", "Ubuntu-24.04", "--", "bash", wsl_path(ROOT / "sandbox_run.sh"),
                                  wsl_path(tmp), wsl_path(binary), "python3", "app.py"],
                                 capture_output=True, encoding="utf8", timeout=120).stdout
        self.assertNotIn("ALLOWED", out)
        self.assertIn("interop-sockets-visible 0", out)
        self.assertIn("interop-env absent", out)
        self.assertIn("tmp-visible 0", out)
        self.assertIn("run-copied-windows-exe blocked", out if exe.exists() else "run-copied-windows-exe blocked")
        self.assertLessEqual(len(out.encode()), 1_000_000)
