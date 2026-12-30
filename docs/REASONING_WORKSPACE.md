# Native reasoning workspace (0.4.5 developer preview)

The opt-in reasoning workspace uses an embedded evidence graph, the native
FiberBundle and HypoKosh/DWM runtime, and a separate ModelWorld ledger. The
ordinary local MCP memory workspace continues to provide its existing tools.

Configure a local, importable encoder function that returns a vector for one
string. Set `MOOLBASE_EMBEDDER=module:function` and
`MOOLBASE_EMBEDDING_ID` to the exact encoder revision. The adapter stores
both identifiers and the dimension, and rejects mismatches before querying or
ingesting. For a closed, existing native graph, copy its full directory to
`<reasoning-dir>/notes` and use `--adopt-existing` only after verifying the
original encoder. A dimension match alone is insufficient.

```sh
moolbase reasoning --dir reasoning-db configure
moolbase reasoning --dir reasoning-db ingest claim.json
moolbase reasoning --dir reasoning-db query "Why did the service fail?"
moolbase mcp --reasoning --dir reasoning-db --config
```

The printed MCP configuration includes the two encoder identifiers. Keep the
encoder module and model files available to that Python environment. The opt-in MCP server
exposes one `reason(query, evidence_limit=4)` tool. It saves scoped reasoning
state and returns a bounded receipt with target ID, evidence excerpts and
lineage, independent support, verification, lattice activation, and
ModelWorld event hashes. It is a state-writing MCP tool.

A claim packet takes this shape.

```json
{
  "claim_id": "service-failure-1",
  "claim": "The service connection failed.",
  "evidence": [
    {
      "source_id": "session-1/turn-4",
      "family_id": "deployment-a",
      "source_text": "Observed: connection refused.",
      "quote": "connection refused.",
      "relation": "supports"
    }
  ]
}
```

The caller assigns stable provenance identifiers and must validate upstream
source identity. Exact quotations must occur in the supplied source text.
Copy-equivalent quotes share derivation lineage, and evidence from one family
is correlated. Proposed support and opposition remain hypothetical. Quoting
a source does not verify its conclusion or prove causation. A packet is an
atomic, idempotent native extraction. Add further witnesses using the same
claim ID and unchanged claim text. Changed replays are rejected.

ModelWorld state uses its existing MWV1 format. The separate ledger
`model-world.mwv` is atomically replaced while the native graph is exclusively
open. Prior state is scoped to the exact query and encoder. Repeating a query
on an unchanged snapshot restores context but does not supply a new evidence
update to the epistemic controller. For a backup, close all reasoning clients
and copy the complete reasoning directory (graph, encoder configuration and
ledger). The ordinary notes backup/export commands do not include this
independent workspace.

The HTTP pilot API remains on its existing embedding and state contract.
General semantic claim extraction and external verification are separate
tasks for the application or a reviewed ingestion pipeline.

For the lossless conversation archive and its candidate-claim view, use
`python scripts/ingest_reasoning_history.py ARCHIVE GRAPH` after configuring
the graph. It verifies source hashes and quotation offsets, filters common
credential patterns, groups exact repeated statements, and uses session
lineage conservatively. The optional `--one-per-session` diagnostic samples
each available source session. Candidate associations remain hypothetical.
The default family prefix matches the existing history conformance graph
(`session149`, for example). Use `--family-prefix` only to match a different
established namespace. Consistency matters when old and new evidence share provenance.
