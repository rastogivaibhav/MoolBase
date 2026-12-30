import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import unittest


class WindowsUtf8Tests(unittest.TestCase):
    @unittest.skipUnless(sys.platform == "win32", "Windows redirected encoding")
    def test_archive_json_is_utf8_even_with_legacy_code_page(self):
        text = "Iris’s preference — नमस्ते 🐈"
        with tempfile.TemporaryDirectory() as tmp:
            db = Path(tmp) / "archive.sqlite"
            with sqlite3.connect(db) as conn:
                conn.execute("create table turns (session_id, ordinal, role, created_at, raw_json)")
                conn.execute("insert into turns values (1, 0, 'user', '', ?)", (json.dumps({"text": text}),))
            conn.close()
            result = subprocess.run(
                [sys.executable, "-m", "moolbase_installer", "archive", "--db", str(db), "session", "1"],
                env=dict(os.environ, PYTHONIOENCODING="cp1252"), capture_output=True, check=True,
            )
            self.assertEqual(json.loads(result.stdout.decode("utf-8"))["raw"]["text"], text)
