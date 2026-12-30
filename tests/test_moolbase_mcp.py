"""Exercise generated MCP settings against a loopback pilot API fixture."""
import contextlib
import importlib.util
import io
import json
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import tempfile
import threading
import unittest

from moolbase_installer.cli import main, _parse_env


@unittest.skipUnless(importlib.util.find_spec("mcp"), "install .[mcp] for SDK integration")
class McpTests(unittest.IsolatedAsyncioTestCase):
    async def test_stdio(self):
        from mcp import ClientSession, StdioServerParameters
        from mcp.client.stdio import stdio_client

        requests = []

        class Handler(BaseHTTPRequestHandler):
            def do_POST(self):
                data = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                requests.append((self.path, self.headers, data))
                if self.path == "/v1/nodes":
                    result = {"id": 42, "idempotent_replay": len(requests) == 3}
                else:
                    result = {"results": [{"id": 42, "content": "blue"}]}
                self.send_response(200)
                self.end_headers()
                self.wfile.write(json.dumps(result).encode())

        api = HTTPServer(("127.0.0.1", 0), Handler)
        self.addCleanup(api.server_close)
        threading.Thread(target=api.serve_forever, daemon=True).start()
        self.addCleanup(api.shutdown)
        with tempfile.TemporaryDirectory() as tmp:
            directory = ["--dir", tmp]
            self.assertEqual(main(["init", "--no-start", "--port", str(api.server_port), *directory]), 0)
            self.assertIn("2b9c9228352a029bcd0f95002a0ae75f4d30b718",
                          (Path(tmp) / "compose.yaml").read_text())
            key = _parse_env(Path(tmp) / ".env")["GRAPHENEDB_API_KEY"]
            self.assertEqual(main(["doctor", *directory]), 0)
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(main(["mcp", "--config", *directory]), 0)
            self.assertNotIn(key, out.getvalue())
            params = StdioServerParameters(**json.loads(out.getvalue())["mcpServers"]["moolbase"])
            async with stdio_client(params) as streams, ClientSession(*streams) as client:
                await client.initialize()
                self.assertEqual({t.name for t in (await client.list_tools()).tools}, {
                    "remember", "recall", "search_lattice", "retrieve_bundle", "retrieve_temporal",
                    "retrieve_explain", "reason_dialectic", "reason_hypokosh", "inspect", "validate_server"})
                for replay in (False, True):
                    reply = await client.call_tool("remember", {"text": "blue"})
                    self.assertFalse(reply.isError, reply)
                    self.assertEqual(json.loads(reply.content[0].text)["replayed"], replay)
                reply = await client.call_tool("recall", {"query": "blue"})
                self.assertIn("blue", reply.content[0].text)
                self.assertTrue((await client.call_tool("remember", {"text": " "})).isError)
                self.assertTrue((await client.call_tool("recall", {"query": "blue", "limit": 11})).isError)
            self.assertEqual(len(requests), 4)
            self.assertTrue(all(r[1]["X-API-Key"] == key for r in requests))
            self.assertTrue(requests[1][1]["Idempotency-Key"])
            self.assertEqual(requests[1][1]["Idempotency-Key"], requests[2][1]["Idempotency-Key"])
            self.assertEqual(requests[3][0], "/v1/search/hybrid")
            self.assertEqual(requests[3][2], {"query": "blue", "top_k": 5})
