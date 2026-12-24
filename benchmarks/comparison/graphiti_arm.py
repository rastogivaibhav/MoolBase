"""Graphiti adapter on embedded FalkorDB (falkordblite). Source family -> hypothesis edges.

structured: saves EntityEdge records directly. No model call, so Graphiti resolves nothing.
pipeline:   sends each observation through Graphiti.add_triplet with a language model, then
            records what Graphiti merged or invalidated on its own.
"""
import asyncio
from datetime import datetime, timezone
import hashlib
import os
import subprocess
import uuid

os.environ["GRAPHITI_TELEMETRY_ENABLED"] = "false"  # Must be set before graphiti_core is imported.

import httpx  # noqa: E402
from openai import AsyncOpenAI  # noqa: E402
from redislite.async_falkordb_client import AsyncFalkorDB  # noqa: E402
from graphiti_core import Graphiti  # noqa: E402
from graphiti_core.cross_encoder.client import CrossEncoderClient  # noqa: E402
from graphiti_core.driver.falkordb_driver import FalkorDriver  # noqa: E402
from graphiti_core.edges import EntityEdge  # noqa: E402
from graphiti_core.embedder import EmbedderClient  # noqa: E402
from graphiti_core.errors import EdgeNotFoundError  # noqa: E402
from graphiti_core.llm_client import LLMRuntime, LLMTransport  # noqa: E402
from graphiti_core.llm_client.config import LLMConfig  # noqa: E402
from graphiti_core.llm_client.openai_generic_client import OpenAIGenericClient  # noqa: E402
from graphiti_core.nodes import EntityNode  # noqa: E402

from common import Rejected, decide, view  # noqa: E402

DIMENSION = 64


class HashEmbedder(EmbedderClient):
    """Deterministic stand-in. It carries no meaning, so similarity search quality is untested."""

    @staticmethod
    def vector(text):
        raw = hashlib.shake_256(text.encode()).digest(DIMENSION)
        return [(b - 127.5) / 127.5 for b in raw]

    async def create(self, input_data):
        return self.vector(input_data if isinstance(input_data, str) else str(input_data[0]))

    async def create_batch(self, input_data_list):
        return [self.vector(t) for t in input_data_list]


class KeepOrder(CrossEncoderClient):
    async def rank(self, query, passages):
        return [(p, 1.0) for p in passages]


class CurlTransport(httpx.AsyncBaseTransport):
    """Reach a model server through a curl binary, e.g. Windows curl.exe from inside WSL."""

    def __init__(self, curl):
        self.curl = curl

    async def handle_async_request(self, request):
        command = [self.curl, "-sS", "--fail-with-body", "-X", request.method,
                   "-H", "Content-Type: application/json", "--data-binary", "@-", str(request.url)]
        done = await asyncio.to_thread(subprocess.run, command, input=request.content,
                                       capture_output=True, timeout=600)
        if done.returncode:
            raise httpx.ConnectError((done.stderr or done.stdout)[-300:].decode(errors="replace"))
        return httpx.Response(200, content=done.stdout, headers={"content-type": "application/json"})


def llm(model, base_url, curl=None):
    """Return (runtime, call counter). The counter shows how often Graphiti asked the model."""
    calls = []

    class Counting(OpenAIGenericClient):
        async def _generate_response(self, *args, **kwargs):
            calls.append(1)
            return await super()._generate_response(*args, **kwargs)

    transport = httpx.AsyncClient(transport=CurlTransport(curl), timeout=600) if curl else None
    client = Counting(
        config=LLMConfig(api_key="local", model=model, small_model=model, base_url=base_url,
                         temperature=0),
        client=AsyncOpenAI(api_key="local", base_url=base_url, http_client=transport, timeout=600))
    return LLMRuntime(model=LLMTransport(client).model(model)), calls


class Store:
    def __init__(self, path, group, hypotheses, runtime=None, pipeline=False):
        self.path, self.group, self.hypotheses = str(path), group, hypotheses
        self.pipeline = pipeline
        # Without a pipeline run Graphiti still wants a model client; this one is never called.
        self.runtime = runtime or llm("unused", "http://127.0.0.1:9/v1")[0]
        self.loop = asyncio.new_event_loop()
        self.observations = []  # pipeline only: what Graphiti did with each added edge
        self.open()

    def run(self, awaitable):
        return self.loop.run_until_complete(awaitable)

    def uid(self, *parts):
        return str(uuid.uuid5(uuid.NAMESPACE_URL, "/".join((self.group, *parts))))

    def open(self):
        async def start():
            self.server = AsyncFalkorDB(dbfilename=self.path)
            self.driver = FalkorDriver(falkor_db=self.server, database=self.group)
            self.graph = Graphiti(graph_driver=self.driver, embedder=HashEmbedder(),
                                  cross_encoder=KeepOrder(), llm_runtime=self.runtime)
            await self.graph.build_indices_and_constraints()
        self.run(start())

    def close(self):
        self.run(self.server.close())

    async def edges(self):
        try:
            return await self.graph.edges.entity.get_by_group_ids([self.group])
        except EdgeNotFoundError:
            return []

    async def node(self, key, name):
        node = EntityNode(uuid=self.uid("node", key), name=name, group_id=self.group,
                          labels=["Entity"], summary="")
        await self.graph.nodes.entity.save(node)  # Generates the name embedding.
        return node

    def add(self, event):
        self.run(self.write(event))

    async def write(self, event):
        retire, kind = event["retire"], event["kind"]
        stored = {e.attributes["event_id"]: e for e in await self.edges()}
        # Graphiti saves merge on uuid, so every guard below belongs to the adapter.
        if not event["id"].strip() or not event["family"].strip():
            raise Rejected("evidence fields must not be blank")
        if event["id"] in stored:
            raise Rejected("evidence ID already exists")
        if event["target"] not in range(len(self.hypotheses)):
            raise Rejected("unknown hypothesis")
        if (kind in ("revoke", "supersede")) != bool(retire):
            raise Rejected("retirement requires revoke or supersede")
        if retire and (retire not in stored or stored[retire].attributes["state"] != "active"
                       or stored[retire].expired_at):
            raise Rejected("choose active evidence to retire")

        family = await self.node("family/" + event["family"], event["family"])
        target = await self.node(f"target/{event['target']}", self.hypotheses[event["target"]])
        now = datetime.now(timezone.utc)
        edge = EntityEdge(
            uuid=self.uid("edge", event["id"]), group_id=self.group,
            source_node_uuid=family.uuid, target_node_uuid=target.uuid,
            name="REFUTES" if kind == "refute" else "SUPPORTS", fact=event["content"],
            created_at=now, valid_at=now, episodes=[],
            attributes={"event_id": event["id"], "family": event["family"], "target": event["target"],
                        "kind": kind, "verified": int(event["verified"]),
                        "state": "audit_only" if kind == "revoke" else "active"})

        if self.pipeline:
            before = {e.uuid for e in await self.edges() if e.expired_at or e.invalid_at}
            result = await self.graph.add_triplet(family, edge, target)
            after = await self.edges()
            self.observations.append({
                "event": event["id"],
                "merged_into": next((e.attributes.get("event_id") for e in result.edges[:1]
                                     if e.uuid != edge.uuid), None),
                "auto_invalidated": sorted(e.attributes["event_id"] for e in after
                                           if (e.expired_at or e.invalid_at) and e.uuid not in before)})
        else:
            await self.graph.edges.entity.save(edge)  # Generates the fact embedding.
        # Replacement first, retirement second: there is no transaction spanning both writes here.
        if retire:
            old = await self.graph.edges.entity.get_by_uuid(stored[retire].uuid, self.group)
            old.expired_at = now
            old.attributes["state"] = "retired"
            await self.graph.edges.entity.save(old)

    def read(self):
        records = []
        for e in self.run(self.edges()):
            a = e.attributes
            # Graphiti's own expiry counts as retirement, whether the adapter or the model set it.
            state = "retired" if (e.expired_at or e.invalid_at) else a["state"]
            records.append({"id": a["event_id"], "target": int(a["target"]), "family": a["family"],
                            "kind": a["kind"], "verified": bool(int(a["verified"])), "state": state})
        facts = view(records, len(self.hypotheses))
        return dict(facts, answer=decide(facts))
