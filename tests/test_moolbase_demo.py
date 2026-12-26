"""Regression tests for the audit.4 CLI demo. No network access required."""
import contextlib
from io import BytesIO, StringIO
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from moolbase_installer.cli import main
from moolbase_installer.demo import display, download


class DemoTests(unittest.TestCase):
    def test_bad_checksum_before_extraction(self):
        with tempfile.TemporaryDirectory() as tmp, patch(
                "moolbase_installer.demo.urlopen", return_value=BytesIO(b"wrong")):
            with self.assertRaisesRegex(ValueError, "Checksum mismatch"):
                download(Path(tmp))
            self.assertEqual(list(Path(tmp).iterdir()), [])

    @patch("moolbase_installer.demo.platform.machine", return_value="x86_64")
    @patch("moolbase_installer.demo.sys.platform", "linux")
    @patch("moolbase_installer.demo.shutil.which", return_value="/bin/cmake")
    @patch("moolbase_installer.demo.download")
    def test_refuses_existing_output(self, fetch, *_):
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stderr(StringIO()):
            self.assertEqual(main(["demo", "--output", tmp]), 1)
            fetch.assert_not_called()

    def test_open_and_reopen(self):
        state = dict(ok=True, receipt=dict(coreExecuted=True, noSilentPromotion=True),
                     status="open", answer=0, bundleHash="abc", targets=[])
        with contextlib.redirect_stdout(StringIO()) as out:
            display(dict(states=[state, state]))
        self.assertIn("reopened: open | No selection", out.getvalue())
        for change in [dict(bundleHash="bad"), dict(answer=1), dict(status="resolved")]:
            with self.assertRaisesRegex(ValueError, "Reopen"):
                display(dict(states=[state, {**state, **change}]))

    def test_unknown_target(self):
        state = dict(ok=True, receipt=dict(coreExecuted=True, noSilentPromotion=True),
                     status="resolved", answer=2, bundleHash="abc", targets=[])
        with self.assertRaisesRegex(ValueError, "target"):
            display(dict(states=[state, state]))
