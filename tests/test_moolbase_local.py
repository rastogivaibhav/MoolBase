"""Run against an installed wheel, from outside the checkout."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class InstalledMemory(unittest.IsolatedAsyncioTestCase):
    def test_custom_claude_profile_before_first_launch(self):
        import tomlkit

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            profile = root / "custom profile"
            codex = root / "codex profile"
            # Simulate installed clients on PATH. Setup must never run them.
            for name in ("codex", "claude"):
                stub = root / (name + (".cmd" if os.name == "nt" else ""))
                stub.write_text("exit 1\\n")
                stub.chmod(0o700)
            env = dict(os.environ, HOME=tmp, USERPROFILE=tmp, APPDATA=tmp,
                       XDG_CONFIG_HOME=tmp, CODEX_HOME=str(codex),
                       CLAUDE_CONFIG_DIR=str(profile), PATH=tmp + os.pathsep + os.environ["PATH"])
            result = subprocess.run([sys.executable, "-m", "moolbase_installer", "setup",
                                     "--verify", "--dir", str(root / "local")],
                                    cwd=tmp, env=env, capture_output=True, text=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.count("MCP server started"), 2)
            doc = tomlkit.parse((codex / "config.toml").read_text(encoding="utf-8"))
            self.assertEqual(set(doc), {"mcp_servers"})
            self.assertEqual(set(doc["mcp_servers"]["moolbase"]), {"command", "args"})
            config = json.loads((profile / ".claude.json").read_text())
            self.assertEqual(set(config), {"mcpServers"})
            self.assertEqual(config["mcpServers"]["moolbase"]["type"], "stdio")
            self.assertFalse((root / ".claude.json").exists())

    def test_changed_launch_settings_are_never_executed(self):
        from unittest.mock import patch
        from moolbase_installer.cli import SetupError
        from moolbase_installer.verification import check_launch

        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "mcp.json"
            path.write_text('{"mcpServers":{"moolbase":{"command":"unexpected"}}}')
            with patch("moolbase_installer.verification.run_check") as launch:
                with self.assertRaises(SetupError):
                    check_launch(path, "mcpServers", {"command": "expected"})
                launch.assert_not_called()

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
                       XDG_CONFIG_HOME=str(config), CODEX_HOME=str(codex.parent),
                       CLAUDE_CONFIG_DIR="")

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
            verified = run("setup", "--verify", "--client", "codex", "--client", "claude-code")
            self.assertEqual(verified.returncode, 0, verified.stderr)
            self.assertEqual(verified.stdout.count("MCP server started"), 2)
            self.assertIn("cannot grant or verify client permissions", verified.stdout)
            self.assertIn("Claude Code: review folder trust", verified.stdout)
            self.assertIn("Codex: check /mcp", verified.stdout)
            self.assertIn("codex --sandbox read-only -c mcp_servers.moolbase.default_tools_approval_mode=prompt", verified.stdout)
            self.assertIn("claude --permission-mode default", verified.stdout)
            self.assertEqual(run("setup").returncode, 0)
            self.assertEqual(before, [p.read_bytes() for p in files + [codex]])
            self.assertEqual(run("doctor").returncode, 0)

            params = StdioServerParameters(**servers["moolbase"].unwrap())
            note = 'Blue Lantern "test"\n\u2603'
            for replay in (False, True):
                async with stdio_client(params) as streams, ClientSession(*streams) as client:
                    await client.initialize()
                    tools = {tool.name: tool.annotations for tool in (await client.list_tools()).tools}
                    self.assertTrue(tools["recall"].readOnlyHint)
                    self.assertFalse(tools["remember"].readOnlyHint)
                    self.assertTrue(tools["remember"].idempotentHint)
                    self.assertFalse(tools["remember"].destructiveHint)
                    if not replay:
                        empty = await client.call_tool("recall", {"query": "verification"})
                        self.assertEqual(json.loads(empty.content[0].text)["results"], [])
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

    def test_lexical_recall_and_compact_batch(self):
        from moolbase_installer.local import LocalMemory

        with tempfile.TemporaryDirectory() as tmp:
            db = LocalMemory(Path(tmp))
            db.remember("timeout during 00 " * 30)
            text = "background " * 80 + "Webcam failed on wake"
            note = db.remember(text)
            for term in ("webcam", "wake"):
                rows = db.recall(term)["results"]
                self.assertEqual([row["id"] for row in rows], [note["id"]])
                self.assertEqual(rows[0]["content"], text)
            batch = json.loads(db.mcp_recall(["webcam vanished after wake", "wake"]))
            col = batch["columns"].index("content")
            excerpt = batch["results"][0][0][col]
            self.assertIn("Webcam failed on wake", excerpt)
            self.assertLess(len(excerpt), 440)
            self.assertIsNone(batch["results"][1][0][col])
            self.assertEqual(db.get_memory(note["id"])["content"], text)
            db.revise(note["id"], 1, text="fixed")
            self.assertEqual(db.recall("webcam")["results"], [])

    def test_identifier_recall(self):
        from moolbase_installer.local import LocalMemory

        with tempfile.TemporaryDirectory() as tmp:
            db = LocalMemory(Path(tmp))
            code = "AB-12"
            a = db.remember("east", collection="orders", attributes={"sku": code, "active": True})
            b = db.remember("west", attributes={"product": code})
            db.remember("AB-12 unrelated", attributes={"sku": "AB-123"})
            db.remember("case variant", attributes={"sku": "ab-12"})
            db.remember("other", workspace="other", attributes={"sku": code})
            def ids(**kwargs):
                return [r["id"] for r in db.recall(**kwargs)["results"]]

            self.assertEqual(ids(query=code), [b["id"], a["id"]])
            self.assertEqual(ids(query=code, limit=1), [b["id"]])
            self.assertEqual(ids(query=code, collection="orders"), [a["id"]])
            self.assertEqual(ids(query=code, attributes={"active": True}), [a["id"]])
            db.save_view("bycode", query=code)
            db.revise(b["id"], 1, attributes={"product": "XY-99"})
            self.assertEqual(ids(view="bycode"), [a["id"]])
            self.assertEqual(ids(query="XY-99"), [b["id"]])
            plain = db.remember("ZX765 text only")
            self.assertIn(plain["id"], ids(query="ZX765"))

    async def test_recall_limit(self):
        from moolbase_installer.integration import server_settings
        from moolbase_installer.verification import session

        async def call(tool, **kwargs):
            result = await client.call_tool(tool, kwargs)
            self.assertFalse(result.isError, result)
            return json.loads(result.content[0].text)

        with tempfile.TemporaryDirectory() as tmp:
            params = server_settings(Path(tmp), "local")
            async with session(params) as client:
                for i in range(11):
                    await call("remember", workspace="caps", text=f"Note {i}")
                capped = await call("recall", workspace="caps", limit=50)
                self.assertEqual(capped["applied_limit"], 10)
                self.assertEqual(len(capped["results"]), 10)
                self.assertTrue((await client.call_tool("recall", {"limit": 0})).isError)
                await call("remember", text="Café", attributes={"sku": "AB-12"})
                await call("remember", text="Second", attributes={"sku": "XY-99"})
                terms = ["XY-99", "AB-12"]
                batch = await call("recall", query=terms, limit=50)
                self.assertEqual(batch["queries"], terms)
                self.assertEqual(batch["applied_limit"], 10)
                for term, group in zip(terms, batch["results"], strict=True):
                    self.assertEqual([dict(zip(batch["columns"], row)) for row in group],
                                     (await call("recall", query=term))["results"])
                for invalid in ([], ["x"] * 4, ["x", " "]):
                    self.assertTrue((await client.call_tool("recall", {"query": invalid})).isError)

    async def test_structured_memories_across_sessions(self):
        from moolbase_installer.integration import server_settings
        from moolbase_installer.verification import session

        async def call(tool, **kwargs):
            result = await client.call_tool(tool, kwargs)
            self.assertFalse(result.isError, result)
            return json.loads(result.content[0].text)

        with tempfile.TemporaryDirectory() as tmp:
            params = server_settings(Path(tmp), "local")
            attrs = {"city": "Oslo", "active": True, "rank": 3, "label": "Q\n\u2603=ok"}
            customer = dict(workspace="harbor", collection="customers", text="Iris pickup", attributes=attrs)
            view = dict(workspace="harbor", name="active", collection="customers", attributes={"active": True})
            async with session(params) as client:
                self.assertEqual((await call("remember", **customer))["id"], 0)
                self.assertTrue((await call("remember", **customer))["replayed"])
                order = await call("remember", workspace="harbor", collection="orders", text="Iris pickup")
                self.assertNotEqual(order["id"], 0)
                link = dict(workspace="harbor", from_id=order["id"], to_id=0, relation="supports")
                edge = await call("link", **link)
                self.assertEqual(edge["origin"], "hypothetical")
                self.assertTrue((await call("link", **link))["replayed"])
                original = await call("get_memory", workspace="harbor", id=0)
                self.assertEqual(original["relationships"][0]["status"], "current")
                self.assertFalse((await call("save_view", **view))["replayed"])
                self.assertTrue((await call("save_view", **view))["replayed"])
                self.assertEqual((await call("recall", workspace="harbor", view="active"))["results"][0]["attributes"], attrs)
                self.assertEqual((await call("recall", workspace="harbor", attributes={"active": "true"}))["results"], [])
                other = await call("remember", workspace="inland", text="Iris delivery")
                self.assertEqual(other["id"], 0)
                self.assertEqual((await call("recall", query="Iris"))["results"], [])

            async with session(params) as client:
                info = await call("catalog", workspace="harbor")
                self.assertEqual(info["workspaces"], ["default", "harbor", "inland"])
                self.assertEqual(info["views"][0]["name"], "active")
                self.assertEqual(len(info["collections"]), 2)
                edit = dict(workspace="harbor", id=0, text="Iris delivery", expected_revision=1,
                            attributes={"active": False})
                self.assertEqual((await call("revise", **edit))["revision"], 2)
                self.assertTrue((await call("revise", **edit))["replayed"])
                self.assertEqual((await call("recall", workspace="harbor", view="active"))["results"], [])
                self.assertEqual((await call("recall", workspace="harbor", query="pickup", limit=1))["results"][0]["id"], order["id"])
                current = await call("get_memory", workspace="harbor", id=0)
                self.assertEqual(current["relationships"][0]["edge_id"], edge["edge_id"])
                self.assertEqual(current["relationships"][0]["status"], "needs_review")
                self.assertEqual(current["relationships"][0]["to_revision"], 1)
                incoming = await call("get_memory", workspace="harbor", id=order["id"])
                self.assertEqual(incoming["relationships"][0]["status"], "needs_review")
                self.assertEqual(current["content"], "Iris delivery")
                self.assertEqual(current["attributes"], {"active": False})
                history = (await call("history", workspace="harbor", id=0))["revisions"]
                self.assertEqual([m["revision"] for m in history], [2, 1])
                self.assertEqual(history[1]["attributes"], attrs)
                for tool, args in [
                    ("revise", dict(edit, text="Stale")),
                    ("link", dict(link, workspace="inland")),
                    ("link", dict(link, to_id=order["id"])),
                    ("save_view", dict(view, query="different")),
                    ("get_memory", {"id": 2, "workspace": "harbor"}),
                    ("remember", {"text": "Invalid", "workspace": "../escape"}),
                    ("recall", {"view": "active", "query": "extra"}),
                    ("recall", {"workspace": "missing"}),
                ]:
                    self.assertTrue((await client.call_tool(tool, args)).isError, tool)
