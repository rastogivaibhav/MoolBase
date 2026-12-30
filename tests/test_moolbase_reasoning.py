import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import moolbase_installer
from moolbase_installer.cli import SetupError
from moolbase_installer.reasoning import ReasoningStore


def fixture_embedding(text):
    # Deterministic fixture. Tests exercise encoder identity and persistence,
    # not the retrieval quality of a particular sentence model.
    return [float(x + 1) for x in hashlib.sha256(text.encode()).digest()[:8]]


class ReasoningWorkspaceTests(unittest.TestCase):
    def test_encoder_claim_replay_and_state(self):
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, {
            "MOOLBASE_EMBEDDER": "test_moolbase_reasoning:fixture_embedding",
            "MOOLBASE_EMBEDDING_ID": "test-encoder-v1",
        }):
            home = Path(tmp)
            store = ReasoningStore(home)
            store.configure()
            claim = "Service connection failed."
            packet = {"claim_id": "service-failure", "claim": claim, "evidence": [
                {"source_id": "session-a/turn-1", "family_id": "session-a",
                 "source_text": "Observed: Service connection failed.", "quote": claim}
            ]}
            first = store.ingest_claim(packet)
            self.assertEqual(int(first["nodes_inserted"]), 2)
            self.assertEqual(int(store.ingest_claim(packet)["nodes_inserted"]), 0)
            with patch.dict(os.environ, {"MOOLBASE_EMBEDDING_ID": "wrong-revision"}):
                counts = store.inspect()
                self.assertEqual(counts["nodes"], 2)
                self.assertEqual(counts["edges"], 1)
                self.assertEqual(counts["world_events"], 0)
                first_page = store.list_records(1)
                second_page = store.list_records(1, first_page["next_cursor"])
                records = first_page["records"] + second_page["records"]
                self.assertEqual({record["kind"] for record in records}, {"claim", "claim_witness"})
                self.assertIsNone(second_page["next_cursor"])
                self.assertEqual(store.inspect(), counts)
            result = store.reason(claim)
            self.assertTrue(result["fiber_bundle"])
            self.assertNotEqual(result["status"], "resolved")
            self.assertFalse(result["resumed"])
            # A second process sees saved state, but an unchanged graph
            # cannot earn stability merely by repeating the query.
            reopened = ReasoningStore(home)
            repeat = reopened.reason(claim)
            self.assertEqual(repeat["world_events_before"], result["world_events_after"])
            self.assertTrue(repeat["resumed"])
            self.assertFalse(repeat["prior_applied"])
            packet["evidence"] = [{"source_id": "session-b/turn-2", "family_id": "session-b",
                                   "source_text": "The service failed again.", "quote": "failed again."}]
            reopened.ingest_claim(packet)
            after = reopened.reason(claim)
            self.assertTrue(after["prior_applied"])
            self.assertGreater(after["snapshot"], repeat["snapshot"])
            self.assertNotEqual(after["status"], "resolved")
            self.assertLessEqual(len(after["evidence"]), 4)
            packet["evidence"][0]["quote"] = "invented evidence"
            with self.assertRaises(SetupError):
                reopened.ingest_claim(packet)
            with patch.dict(os.environ, {"MOOLBASE_EMBEDDING_ID": "wrong-revision"}):
                with self.assertRaisesRegex(SetupError, "match"):
                    reopened.reason(claim)


class CompactReasoningMcpTests(unittest.IsolatedAsyncioTestCase):
    async def test_compact_receipt_in_fresh_stdio_sessions(self):
        from mcp import ClientSession, StdioServerParameters
        from mcp.client.stdio import stdio_client

        env = {
            "MOOLBASE_EMBEDDER": "test_moolbase_reasoning:fixture_embedding",
            "MOOLBASE_EMBEDDING_ID": "test-encoder-v1",
            "PYTHONPATH": os.pathsep.join([str(Path(moolbase_installer.__file__).resolve().parent.parent),
                                           str(Path(__file__).resolve().parent)]),
        }
        with tempfile.TemporaryDirectory() as tmp, patch.dict(os.environ, env):
            store = ReasoningStore(Path(tmp))
            store.configure()
            claim = "Service connection failed."
            store.ingest_claim({"claim_id": "failure", "claim": claim, "evidence": [
                {"source_id": "turn-a", "family_id": "session-a", "source_text": claim, "quote": claim}
            ]})
            params = StdioServerParameters(command=sys.executable,
                args=["-m", "moolbase_installer", "mcp", "--reasoning", "--dir", tmp], env=env, cwd=tmp)
            previous = None
            for _ in range(2):
                async with stdio_client(params) as streams, ClientSession(*streams) as session:
                    await session.initialize()
                    self.assertEqual([t.name for t in (await session.list_tools()).tools], ["reason"])
                    response = await session.call_tool("reason", {"query": claim, "evidence_limit": 2})
                    self.assertFalse(response.isError)
                    receipt = response.structuredContent or json.loads(response.content[0].text)
                    self.assertTrue(receipt["fiber_bundle"])
                    self.assertLessEqual(len(receipt["evidence"]), 2)
                    if previous is not None:
                        self.assertTrue(receipt["resumed"])
                        self.assertEqual(receipt["world_events_before"], previous["world_events_after"])
                    previous = receipt
