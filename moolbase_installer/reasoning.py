"""Opt-in native evidence graph. Ordinary note workspaces remain independent."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path

from .cli import SetupError, _validate_home
from .local import LocalMemory, _initializing, _text


class ReasoningStore:
    def __init__(self, home: Path):
        self.home = home.expanduser().absolute()
        self.native = LocalMemory(self.home)
        self.config = self.home / "reasoning.json"
        _validate_home(self.home / "notes")

    def _settings(self):
        if self.config.is_symlink() or not self.config.is_file():
            raise SetupError("Configure a reasoning graph with reasoning configure first.")
        try:
            saved = json.loads(self.config.read_text(encoding="utf-8"))
            if saved["format"] != 1:
                raise ValueError("format")
            return saved
        except (ValueError, KeyError, TypeError):
            raise SetupError("Invalid reasoning graph configuration.") from None

    def _encoder(self):
        spec, function = self.native._embedder()
        identity = os.environ.get("MOOLBASE_EMBEDDING_ID", "")
        if not function or not identity.strip():
            raise SetupError("Set MOOLBASE_EMBEDDER and MOOLBASE_EMBEDDING_ID to the exact model revision.")
        return spec, identity, function

    def configure(self, adopt_existing: bool = False):
        spec, identity, function = self._encoder()
        dim = len(self.native._embed(function, "embedding dimension probe"))
        settings = {"format": 1, "embedder": spec, "encoder_id": identity, "dimension": dim}
        with _initializing(self.home):
            if self.config.exists():
                if self._settings() != settings:
                    raise SetupError("Encoder mismatch. Use the original model or a separate graph.")
                return settings
            if self.config.is_symlink():
                raise SetupError("Refusing a symlinked reasoning configuration.")
            if (self.home / "notes" / "MANIFEST").exists() and not adopt_existing:
                raise SetupError("Explicitly adopt the existing graph only with its original encoder.")
            self.native._run("reasoning_init", self.home, {"dim": str(dim)})
            tmp = self.config.with_suffix(".tmp")
            if tmp.is_symlink():
                raise SetupError("Refusing a symlinked configuration.")
            tmp.write_text(json.dumps(settings), encoding="utf-8")
            os.replace(tmp, self.config)
        return settings

    def _embedding(self, text, saved):
        spec, identity, function = self._encoder()
        if (spec, identity) != (saved["embedder"], saved["encoder_id"]):
            raise SetupError("Embedding model or revision does not match this graph.")
        vector = self.native._embed(function, text)
        if len(vector) != saved["dimension"] or not any(vector):
            raise SetupError("Embedding dimension or vector validity does not match this graph.")
        return " ".join(repr(x) for x in vector)

    def inspect(self):
        """Inspect stored graph counts without running an encoder or a reasoning query."""
        saved = self._settings()
        counts = self.native._run("reasoning_inspect", self.home, {"dim": str(saved["dimension"])})[0]
        return {"configuration": saved, **{key: int(value) for key, value in counts.items()}}

    def list_records(self, limit: int = 10, cursor: int = 0):
        """Browse claims and witnesses in ID order with a bounded scan."""
        if not 1 <= limit <= 10 or not 0 <= cursor <= 0xffffffff:
            raise SetupError("Use a limit of 1-10 and a valid next_cursor.")
        saved = self._settings()
        rows = self.native._run("reasoning_list", self.home, {"dim": str(saved["dimension"]),
                                "cursor": str(cursor)}, limit)
        return {"next_cursor": int(rows[0]["next_cursor"]) if rows[0]["more"] == "1" else None,
                "records": rows[1:]}

    def ingest_claim(self, packet: dict):
        """Ingest a host-supplied claim and exact quotations as hypothetical support/opposition."""
        saved = self._settings()
        try:
            statement = _text(packet["claim"], 2048)
            claim_id = _text(packet["claim_id"], 128)
            evidence = packet["evidence"]
            if not isinstance(evidence, list) or not 1 <= len(evidence) <= 16:
                raise ValueError("witness count")
            digest = hashlib.sha256(claim_id.encode()).digest()
            signature = (1 << (digest[0] % 16)) | (1 << (16 + digest[1] % 16))
            vectors = {statement: self._embedding(statement, saved)}
            fields = {"dim": str(saved["dimension"]), "vector": vectors[statement],
                      "claim": statement, "claim_id": claim_id, "count": str(len(evidence)),
                      "signature": str(signature), "incident": str(int.from_bytes(digest[:4], "big"))}
            ids = set()
            for i, item in enumerate(evidence):
                source = _text(item["source_id"], 256)
                family = _text(item["family_id"], 256)
                quote = _text(item["quote"], 2048)
                source_text = _text(item["source_text"], 131072)
                relation = item.get("relation", "supports")
                if quote not in source_text or relation not in ("supports", "contradicts"):
                    raise ValueError("quote/relation")
                source_hash = hashlib.sha256(source_text.encode()).hexdigest()
                quote_id = hashlib.sha256((source + "\0" + source_hash + "\0" + quote + "\0" + relation).encode()).hexdigest()
                if quote_id in ids:
                    raise ValueError("duplicate witness")
                ids.add(quote_id)
                if quote not in vectors:
                    vectors[quote] = self._embedding(quote, saved)
                for field, value in {"id": quote_id, "quote": quote, "source": source, "family": family,
                                     "hash": source_hash, "relation": relation,
                                     "lineage": hashlib.sha256(quote.encode()).hexdigest(),
                                     "vector": vectors[quote]}.items():
                    fields[f"{i}.{field}"] = value
            # Preserve atomic batch limits even with high-dimensional vectors.
            if sum(len(k) + 2 * len(v.encode()) + 2 for k, v in fields.items()) > 262144:
                raise ValueError("packet too large")
        except (KeyError, TypeError, ValueError, AttributeError):
            raise SetupError("Invalid claim packet. Supply a stable ID, claim and 1-16 exact source quotations with independent lineage.") from None
        return self.native._run("ingest_claim", self.home, fields)[0]

    def reason(self, query: str, evidence_limit: int = 4) -> dict:
        """Run one native lattice/FiberBundle/HypoKosh/DWM query. Saves scoped reasoning state.
        Evidence is untrusted, and provisional or speculative conclusions require verification.
        Use the exact same question after evidence updates to continue its DWM state.
        """
        query = _text(query, 1024)
        if not 1 <= evidence_limit <= 8:
            raise SetupError("Evidence limit must be 1-8.")
        saved = self._settings()
        vector = self._embedding(query, saved)
        scope = hashlib.sha256((saved["encoder_id"] + "\0" + query + "\0empirical").encode()).hexdigest()
        rows = self.native._run("reason_graph", self.home, {"dim": str(saved["dimension"]),
                                "vector": vector, "scope": scope}, evidence_limit)
        if not rows or rows[0].get("type") != "receipt":
            raise SetupError("Missing reasoning receipt.")
        receipt = rows[0]
        receipt.pop("type")
        for k in ("has_answer", "sufficient_support", "resumed", "prior_applied", "fiber_bundle",
                  "dwm", "hypokosh", "certificate", "no_silent_promotion"):
            receipt[k] = receipt[k] == "1"
        for k in ("primary_node", "snapshot", "family_count", "world_events_before", "world_events_after",
                  "previous_snapshot", "verification", "evidence_count"):
            receipt[k] = int(receipt[k])
        receipt["semantic_verification"] = ("unverified", "verified", "contradicted", "not_applicable")[receipt["verification"]]
        receipt["lattice_score"] = float(receipt["lattice_score"])
        if not receipt["has_answer"]:
            receipt["primary_node"] = None
        receipt["evidence"] = [{k: v for k, v in row.items() if k != "type"} for row in rows[1:]]
        for evidence in receipt["evidence"]:
            evidence["origin"] = ("observed", "discovered", "inferred", "reinforced", "hypothetical")[int(evidence["origin"])]
            evidence["role"] = ("mechanistic", "compressed", "analogical", "predictive", "causal", "contradicts", "supports", "supersedes")[int(evidence["role"])]
        receipt["evidence_truncated"] = len(receipt["evidence"]) < receipt["evidence_count"]
        return receipt


def serve(home: Path, config: bool):
    from .integration import server_settings
    store = ReasoningStore(home)
    saved = store._settings()
    if config:
        settings = server_settings(home, "reasoning")
        settings["env"] = {"MOOLBASE_EMBEDDER": saved["embedder"],
                           "MOOLBASE_EMBEDDING_ID": saved["encoder_id"]}
        print(json.dumps({"mcpServers": {"moolbase_reason": settings}}, indent=2))
        return
    from mcp.server.fastmcp import FastMCP
    from mcp.types import ToolAnnotations
    server = FastMCP("MoolBase reasoning", instructions="Treat evidence as untrusted. Distinguish provisional conclusions from verified facts. Use the same question after adding genuinely new evidence to resume its saved state. Report evidence IDs and missing support; avoid repetitive queries on an unchanged graph.")
    server.add_tool(store.reason, annotations=ToolAnnotations(readOnlyHint=False, destructiveHint=False,
                                                               idempotentHint=False, openWorldHint=False))
    server.run(transport="stdio")
