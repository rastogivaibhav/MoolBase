import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

import shards


ADAPTER = """
import json, sys
t = json.load(sys.stdin)
assert set(t) == {"id", "input", "system"}
print(json.dumps(dict(id=t["id"], system=t["system"], status="ok", result=t["input"],
                      receipt=dict(provider="local", requested_model="echo", model="echo"))))
"""


class Shards(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.tasks = self.root / "tasks.jsonl"
        self.tasks.write_bytes(b"".join(shards.encode(dict(id=str(i), input=i)) + b"\n"
                                        for i in range(5)))
        self.merged = self.root / "merged.json"
        self.first = self.root / "shard-0.json"

    def cli(self, *args, adapter=ADAPTER, fail=False):
        command = [sys.executable, str(Path(shards.__file__).resolve()), args[0],
                   "--directory", str(self.root), "--tasks", str(self.tasks),
                   "--system", "demo", "--count", "2", "--revision", "v1", *args[1:]]
        if args[0] == "run":
            command += ["--adapter", sys.executable, "-c", adapter]
        result = subprocess.run(command, capture_output=True, timeout=15)
        self.assertEqual(result.returncode, int(fail), result.stderr)
        self.assertNotIn(b"Traceback", result.stderr)
        if fail:
            self.assertFalse(self.merged.exists())

    def test_resume_and_order(self):
        self.cli("run", "--index", "1")
        self.cli("merge", fail=True)
        self.cli("run", adapter="raise SystemExit(9)", fail=True)
        self.assertFalse(self.first.exists())
        self.cli("run")
        self.cli("run", adapter="raise SystemExit(9)")
        self.cli("merge")
        merged = json.loads(self.merged.read_bytes())
        self.assertEqual([r["result"] for r in merged["rows"]], list(range(5)))
        self.assertEqual(merged["rows_sha256"], shards.digest(merged["rows"]))

    def test_resume_rejects_drift(self):
        self.cli("run")
        self.cli("run", "--revision", "v2", fail=True)
        self.tasks.write_bytes(self.tasks.read_bytes().replace(b'"input":1', b'"input":9'))
        self.cli("merge", fail=True)
        self.cli("run", fail=True)
        self.tasks.write_bytes(self.tasks.read_bytes() * 2)
        self.cli("run", fail=True)

    def test_bad_adapter(self):
        for code in ("print('invalid')", "print('[]')", ADAPTER.replace('"ok"', '"failed"')):
            self.cli("run", adapter=code, fail=True)
        self.cli("run", "--timeout", "0.05", adapter="import time; time.sleep(2)", fail=True)
        self.assertFalse(self.first.exists())

    def test_invalid_shards(self):
        self.cli("run")
        original = self.first.read_bytes()
        extra = self.root / "shard-2.json"
        extra.write_bytes(original)
        self.cli("merge", fail=True)
        extra.unlink()
        self.first.write_bytes(original[:-4])
        self.cli("run", fail=True)
        for change in ("duplicate", "missing", "provider", "model", "requested_model",
                       "wrong system", "no receipt", "checksum"):
            with self.subTest(change=change):
                shard = json.loads(original)
                rows = shard["rows"]
                if change == "duplicate":
                    rows[1] = rows[0]
                elif change == "missing":
                    rows.pop()
                elif change == "no receipt":
                    del rows[0]["receipt"]
                elif change == "wrong system":
                    rows[0]["system"] = "other"
                elif change != "checksum":
                    rows[0]["receipt"][change] = "other"
                shard["rows_sha256"] = shards.digest(rows) if change != "checksum" else ""
                self.first.write_bytes(shards.encode(shard))
                self.cli("merge", fail=True)


if __name__ == "__main__":
    unittest.main()
