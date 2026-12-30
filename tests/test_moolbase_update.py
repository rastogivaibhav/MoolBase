import contextlib
import io
import json
import unittest
from unittest.mock import patch

from moolbase_installer.cli import main


class UpdateTests(unittest.TestCase):
    def test_version_ordering(self):
        for installed, latest, expected in (
            ("0.4.4", "0.4.3", False),
            ("0.4.4", "0.4.4", False),
            ("0.4.9", "0.4.10", True),
        ):
            with self.subTest(installed=installed, latest=latest):
                response = io.BytesIO(json.dumps({"info": {"version": latest}}).encode())
                with patch("importlib.metadata.version", return_value=installed), \
                     patch("urllib.request.urlopen", return_value=response), \
                     contextlib.redirect_stdout(io.StringIO()) as out:
                    self.assertEqual(main(["update", "--check"]), 0)
                self.assertEqual(json.loads(out.getvalue())["update_available"], expected)

    def test_update_with_windows_console_encoding(self):
        raw = io.BytesIO()
        with patch("importlib.metadata.version", return_value="0.4.3"), \
             patch("subprocess.run") as run, \
             contextlib.redirect_stdout(io.TextIOWrapper(raw, encoding="cp1252")):
            run.return_value.returncode = 0
            self.assertEqual(main(["update"]), 0)
        self.assertEqual(run.call_args.args[0][1:], ["-m", "pip", "install", "--upgrade", "moolbase"])
