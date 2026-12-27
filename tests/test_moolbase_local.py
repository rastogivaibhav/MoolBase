"""Run against an installed wheel, from outside the checkout."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class InstalledMemory(unittest.IsolatedAsyncioTestCase):
    async def test_setup_and_persistence(self):
        import tomlkit
        from mcp import ClientSession, StdioServerParameters
        from mcp.client.stdio import stdio_client

        with tempfile.TemporaryDirectory(prefix="memory test ") as tmp:
            root = Path(tmp)
            config = root / "config"
            codex = root / ".codex/config.toml"
            codex.parent.mkdir()
            codex.write_text('# preserve me\n[mcp_servers.other]\ncommand = "other"\n')
            if sys.platform == "darwin":
                config = root / "Library/Application Support"
            files = [root / ".cursor/mcp.json", root / ".claude.json",
                     config / "Claude/claude_desktop_config.json", config / "Code/User/mcp.json"]
            for path in files:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('{"keep": true}')
            env = dict(os.environ, HOME=tmp, USERPROFILE=tmp, APPDATA=str(config),
                       XDG_CONFIG_HOME=str(config), CODEX_HOME=str(codex.parent))

            def run(*args):
                return subprocess.run([sys.executable, "-m", "moolbase_installer", *args],
                                      env=env, cwd=root, capture_output=True, text=True, timeout=30)

            first = run("setup")
            self.assertEqual(first.returncode, 0, first.stderr)
            self.assertFalse((root / ".moolbase/.env").exists())
            self.assertIn("# preserve me", codex.read_text())
            servers = tomlkit.parse(codex.read_text())["mcp_servers"]
            self.assertEqual(servers["other"]["command"], "other")
            for path in files:
                doc = json.loads(path.read_text())
                self.assertTrue(doc["keep"])
                self.assertIn("moolbase", doc["servers" if path == files[-1] else "mcpServers"])
            before = [p.read_bytes() for p in files + [codex]]
            self.assertEqual(run("setup").returncode, 0)
            self.assertEqual(before, [p.read_bytes() for p in files + [codex]])
            self.assertEqual(run("doctor").returncode, 0)

            params = StdioServerParameters(**servers["moolbase"].unwrap())
            note = 'Blue Lantern "test"\n\u2603'
            for replay in (False, True):
                async with stdio_client(params) as streams, ClientSession(*streams) as client:
                    await client.initialize()
                    saved = await client.call_tool("remember", {"text": note})
                    self.assertFalse(saved.isError, saved)
                    result = json.loads(saved.content[0].text)
                    self.assertEqual(result["replayed"], replay)
                    found = await client.call_tool("recall", {"query": "lantern"})
                    hits = json.loads(found.content[0].text)["results"]
                    self.assertEqual([h["content"] for h in hits], [note])
                    self.assertEqual(hits[0]["id"], result["id"])
            for invalid in ('{"mcpServers":{"moolbase":{"command":"custom"}}}', '{bad json'):
                files[0].write_text(invalid)
                self.assertNotEqual(run("setup", "--client", "cursor").returncode, 0)
                self.assertEqual(files[0].read_text(), invalid)
