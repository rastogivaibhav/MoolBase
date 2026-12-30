# MoolBase by RASVAI

**An embedded C++20 database for agent memory that changes when evidence changes.** Store observations, vectors and typed relationships locally. Compare competing explanations, group copied reports by source and keep a decision receipt showing why an answer changed. Your application supplies hypotheses, provenance and verification.

[Connect an MCP client](docs/MOOLBASE_INIT.md#connect-an-mcp-client) · [Use MoolBase as a database](docs/AGENT_DATABASE_GUIDE.md) · [Native reasoning workspace](docs/REASONING_WORKSPACE.md) · [Try the Evidence Lab](https://moolbase.rasvai.com/explore) · [Integrate from C++ or Python](docs/AGENT_INTEGRATION.md)

## Install local memory for your AI assistant

Use Python 3.10 or newer. Close the clients you want to connect, then run these commands in a terminal.

```sh
pip install moolbase
moolbase setup --verify
```

To update an existing installation in place, run `moolbase update`. This uses
the same Python environment to install the newest PyPI release, preserving your
local memories and client configuration. Use `moolbase update --check` to check
first, then run `moolbase setup --verify` after the update.

For versions before 0.4.4, run `python -m pip install --upgrade moolbase` in the Python environment that owns the CLI. Close connected clients before upgrading. On Windows, wait for the updater's completion message before running setup again.

[MoolBase 0.4.5 on PyPI](https://pypi.org/project/moolbase/0.4.5/) includes the native engine for Windows x64, Linux x86_64 (glibc 2.34+) and Apple Silicon Macs running macOS 26 or later. No Docker, compiler or API key is needed on these platforms.

Setup connects detected Codex, Claude Code, Claude Desktop, Cursor and VS Code profiles through the Model Context Protocol (MCP). These clients share local memory. To connect only Codex, use `moolbase setup --verify --client codex` as the second command.

**What verification checks**

MoolBase writes a temporary note, recalls it in a second MCP session and removes the test database. It checks each selected profile's saved settings and confirms the server lists all 12 local tools. Setup cannot grant client permissions or verify sign-in.

### See what is stored

Your first step after installation is to inspect the database.

```sh
moolbase doctor --backend local
moolbase catalog
moolbase memory recall --limit 10
```

Use `moolbase catalog --workspace demo` to inspect a named workspace, and
`moolbase memory recall --workspace demo --collection orders --limit 10` to
browse a collection. Replace the example names with names from your catalog.
Read a returned ID using `moolbase memory get 0` and `moolbase memory history 0`
with the corresponding workspace. `moolbase export demo.json --workspace demo`
exports the complete workspace, including revisions, links and saved views.
The export is private. MCP clients can page through further records.

A fresh local database is empty until you write or import records. Setup does
not import agent conversations automatically. See the [database onboarding guide](docs/AGENT_DATABASE_GUIDE.md) for copy-paste prompts, structured data and agent project instructions.

### First run and manual approvals

Setup detects Claude Code on your `PATH` even before its first launch. If you use a custom profile, run setup and your client with the same `CLAUDE_CONFIG_DIR` or `CODEX_HOME`. Setup leaves your permission rules unchanged.

Open a terminal in a folder you trust. Choose the command for your client. These options apply only to this session.

**Codex without administrator rights** — Request approval for each MoolBase call, including reads.

```sh
codex --sandbox read-only -c mcp_servers.moolbase.default_tools_approval_mode=prompt
```

This keeps shell access read-only without administrator setup. Approved MoolBase calls can still save notes. If the bundled executable reports an incomplete local package, use the standalone Codex CLI.

**Claude Code** — Start in default permission mode.

```sh
claude --permission-mode default
```

Complete sign-in if prompted, review the folder trust request and check that manual mode is active. Existing permission rules can affect which calls prompt you.

In either client, run `/mcp` and look for `moolbase`. Ask the assistant to inspect the catalog and explain its workspaces, collections and saved views. Then ask it to create a synthetic record in workspace `demo`, collection `orders`, with an exact order code and status attributes. Review writes before selecting **Allow** in Codex or **Yes** in Claude Code.

In a fresh chat, ask it to retrieve the order by its exact code, inspect its revision, and update its status. The [database onboarding guide](docs/AGENT_DATABASE_GUIDE.md) provides the full example.

## How local memory works

A **workspace** is a separate database. Inside it, a **collection** groups **memories** like rows in a table. Each memory has an ID, text and optional **attributes** such as `city="Oslo"` and `active=true`. A **relationship** links two memories. A **view** reruns a saved search against current revisions. **History** keeps earlier revisions under the same memory ID.

You can start with just a note. MoolBase uses the `default` workspace and `notes` collection in `~/.moolbase/local/notes`. For a named workspace, include its name on every call. Workspaces organize data. They do not restrict access by connected clients.

### 12 local MCP tools

| Tool | What it does |
| --- | --- |
| `remember` | Save a note and create its workspace and collection on first use. |
| `recall` | Search keywords, filter attributes or run a saved view. Codes like `AB-12` match exact string attributes first. |
| `catalog` | List workspaces and inspect a workspace's collections, counts and saved views. |
| `get_memory` | Read one memory by ID, including its current revision and links. |
| `revise` | Append a correction using the current revision number. Keep the memory ID. |
| `history` | Read previous text and attributes, newest revision first. |
| `link` | Connect two memories with a directed, hypothetical relationship. |
| `save_view` | Name a reusable search so you can run it again as records change. |
| `unlink` | Remove a relationship. |
| `forget` | Permanently delete a memory, its revisions and links. |
| `delete_view` | Remove a saved search. |
| `health` | Inspect integrity, counts, file sizes and retrieval mode. |

**Recall limits in 0.4.3** — Local `recall` returns up to 5 matches by default. A request like `limit=50` now returns up to 10 matches with `applied_limit: 10` instead of failing. Use a positive limit.

Default text search uses BM25 over current notes that match your filters. It scans those notes on each query. Workspaces with a configured embedding model keep vector search. MCP returns excerpts of long notes. In a batch, a repeated excerpt for the same ID has null content. Use `get_memory` with that ID to read the full note.

**Automatic evidence chains** — When you search, local `recall` follows current links from the first two matches on the page. It looks in both directions up to three hops, checks up to 96 edges and returns at most six steps under `evidence`. Collection and attribute filters apply at every step. Browsing without a query does not expand links.

Each step gives the reached `id`, its revision, the hop number and the original `from_id`, `relation` and `to_id`. Linked notes outside the direct results include an excerpt of up to 600 characters. The selector favors query matches and reported outcomes, keeps short lists and comparison tables together, and marks gaps with an ellipsis. It can omit context. Links are hypothetical. Read the full notes with `get_memory` before relying on them. Batch evidence follows query order. Set `evidence=false` for direct results only.

### Try a correction across two clients

In Codex, ask

> In MoolBase workspace harbor, remember "Iris prefers pickup" in customers with city Oslo and active true. Save a view called active_oslo for active customers in Oslo. Run it.

In a new Claude Code chat connected to the same installation, ask

> In MoolBase workspace harbor, run active_oslo. Revise Iris's memory to "Iris prefers delivery" with city Oslo and active false. Run the view again and show the history.

In an empty workspace the view goes from one match to zero. History shows both preferences. Use `revise` for a correction. Saving different text with `remember` creates another memory. Links to older revisions show `needs_review`.

See the [data model and tool arguments](docs/DATA_MODEL.md) and [setup troubleshooting](docs/MOOLBASE_INIT.md#verify-the-connection).

### CLI reference

| Command | Purpose |
| --- | --- |
| `moolbase version [--check]` | Installed version and optional PyPI comparison. |
| `moolbase update [--check] [--pre]` | Upgrade in place, check only, or allow prereleases. |
| `moolbase setup --verify`, `doctor --backend local` | Configure clients and validate local memory. |
| `moolbase memory remember "Blue Lantern"`, `memory recall "Lantern"` | Write and search local notes. |
| `moolbase memory get 0`, `memory history 0` | Read a memory and revisions (replace 0 with its ID). |
| `moolbase catalog`, `validate` | Inspect workspaces and check integrity. |
| `moolbase backup backup-dir` | Copy workspaces to an empty directory. |
| `moolbase export notes.json`, `import notes.json --workspace copy` | Export and import into a new workspace. |
| `moolbase archive sessions\|session\|search\|claims\|tool-output` | Read an existing compatible private SQLite conversation archive; requires separately imported data. |
| `moolbase mcp --backend local --config` | Print local MCP configuration. Omit `--config` to serve stdio. |
| `moolbase reasoning --dir reasoning-db configure` | Bind an independent native reasoning graph to an exact encoder. |
| `moolbase reasoning --dir reasoning-db ingest claim.json` | Ingest a source-checked claim packet. |
| `moolbase reasoning --dir reasoning-db query "question"` | Run lattice, FiberBundle, HypoKosh and DWM reasoning; persist the receipt state. |
| `moolbase mcp --reasoning --dir reasoning-db --config` | Print the compact reasoning MCP configuration. |
| `moolbase init`, `status`, `demo` | Optional native Docker pilot setup/status and Linux demo. |
| `moolbase api PATH --method GET`, `api PATH --data JSON` | Call a running authenticated pilot HTTP server. POST is the default. |

Use `moolbase --help` and each subcommand's `--help` for arguments. For example, `moolbase memory --dir my-db remember "Blue Lantern" --workspace harbor --collection projects`.

### Native reasoning in 0.4.5

Starting with 0.4.5, the optional [embedded reasoning workspace](docs/REASONING_WORKSPACE.md)
provides an encoder-bound claim graph, persistent ModelWorld and a compact
native reasoning MCP tool. Configure a compatible encoder, ingest explicit claim packets
with source and evidence-family identifiers, and query the graph using one
`reason` call. The compact receipt carries evidence, uncertainty and state.
This is an independent workspace from ordinary notes. [Reasoning setup and example packet](docs/REASONING_WORKSPACE.md).

### Optional HTTP MCP tools

With a configured, running audit.4 pilot server, `moolbase mcp --backend http --config` prints the HTTP-backed MCP configuration. Its ten tools are `remember`, `recall`, `search_lattice`, `retrieve_bundle`, `retrieve_temporal`, `retrieve_explain`, `reason_dialectic`, `reason_hypokosh`, `inspect` and `validate_server`. Reasoning outputs are evidence-qualified hypotheses. The HTTP backend has its own database; local setup uses embedded memory.

For example, use `moolbase api /v1/admin/inspect --method GET` and `moolbase api /v1/admin/validate`. See the [HTTP API reference](https://moolbase.rasvai.com/api) for further endpoints and request bodies.

**Windows signing:** 0.4.5 passed Windows CI, but Smart App Control may block its
unsigned native engine. The [0.4.6 signing plan](docs/WINDOWS_CODE_SIGNING.md)
describes the public-trust signing options under investigation.

## What happens when a user corrects a preference?

In the [runnable memory example](examples/customer_showcase/python_memory.py), replacing the original EU preference leaves other records supporting EU. The decision then changes as new evidence arrives.

| Evidence | Answer | Status |
| --- | --- | --- |
| Original record replaced, older copies still active | EU | Resolved |
| Equal support for EU and US | No selection | Open |
| Independent order confirms the change | US | Resolved |
| Stale records retired and files reopened | US | Resolved |

The example uses synthetic data. Resolved means the configured evidence policy was satisfied.

## Which database fits?

Use [SQLite for a local change log](docs/CORRECTED_EVIDENCE.md) if a simple update rule is enough. Evaluate MoolBase when a decision can become contested and the application needs to show why. [Compare SQLite, Graphiti and MoolBase on the same corrections](benchmarks/comparison/README.md) or [choose by workload](docs/CHOOSING_A_DATABASE.md).

## Evaluation builds

**C++ integration and HTTP server:** [audit.4](https://moolbase.rasvai.com/RELEASE_v0.6.0-audit.4.html) includes the [server and storage fixes](CHANGELOG.md). Use the packages below or [build the same source](docs/DEVELOPER_QUICKSTART.md#build-the-fixed-source) at `2b9c9228352a029bcd0f95002a0ae75f4d30b718`.

**Evidence Lab parity only:** Follow the [audit.3 replay instructions](docs/DEVELOPER_QUICKSTART.md#evidence-lab-parity). These older packages have known defects. [v0.6.0-alpha.2](https://github.com/rastogivaibhav/MoolBase/releases/tag/v0.6.0-alpha.2) remains the original developer preview. Audit builds are evaluation packages, not GA releases.

> **Experimental cognitive research:** The L00–L14 C++ research programme is documented in [Native cognitive cycle](docs/NATIVE_COGNITIVE_CYCLE.md) and [L15 closure and limitations](docs/COGNITIVE_RESEARCH_CLOSURE.md). These source capabilities are not included in the previously published audit.3 binaries. No new public release or GA claim is made here.

**Run the [native demo](docs/MOOLBASE_INIT.md#run-the-native-demo)** on Linux x86_64 from this checkout. Install the launcher in a virtual environment, then run `moolbase demo` to build the audit.4 examples and inspect the decisions. The [Docker source build](docs/MOOLBASE_INIT.md#build-from-moolbase-source-before-docker-hub-publication) is optional.

**Start:** [Five-minute path](https://moolbase.rasvai.com/INSTALL.html) · [Interactive tutorial](https://moolbase.rasvai.com/learn.html) · [Observation/receipt exchange](https://moolbase.rasvai.com/API_EXAMPLE.html) · [Capabilities and maturity](https://moolbase.rasvai.com/CAPABILITIES.html) · [Integration guide](docs/AGENT_INTEGRATION.md).

**Your application supplies targets, evidence roles, provenance families and verification.** MoolBase does not infer these from prose or authenticate sources. Scores are not probabilities; resolved means the configured policy was satisfied. Applications separately persist receipts and prior reasoning state. Production-scale performance and external customer benefits remain unestablished.

[![CI](https://github.com/rastogivaibhav/MoolBase/actions/workflows/ci.yml/badge.svg)](https://github.com/rastogivaibhav/MoolBase/actions/workflows/ci.yml)
[![Alpha release gate](https://github.com/rastogivaibhav/MoolBase/actions/workflows/alpha-release-gate.yml/badge.svg)](https://github.com/rastogivaibhav/MoolBase/actions/workflows/alpha-release-gate.yml)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue)](LICENSE)

**Store the evidence. Preserve the alternatives. Know why belief changed.**

### Full stack at a glance

MoolBase combines a persistent evidence database with deterministic reasoning structures rather than treating agent memory as a single retrieval layer:

- **MoolBase Core** — embedded C++20 storage for evidence, vectors, provenance, typed causal relationships, WAL/checkpoint durability, validation and versioned state. Historical package/API names remain `GrapheneDB` / `graphene`.
- **Dense hexagonal lattice topology** — durable axial `q/r/layer` coordinates, validated same-layer and cross-layer bonds, deterministic placement and optional lattice-aware retrieval. It is a database topology/retrieval primitive, not a material-science simulator.
- **FiberBundle** — a deterministic, hashable projection of evidence paths grouped by target, role and lineage, designed to distinguish raw path multiplicity from genuinely independent support.
- **HypoKosh / Hypothesis Engine** — preserves and competes alternative hypotheses, performs governed convergence or abstention, and emits inspectable hypothesis/decision events.
- **DWM / Dialectic Engine** — applies material opposition, challenge, bounded reopen/re-expansion and governed revision/synthesis when the evidence process warrants it.
- **Epistemic receipts** — compact machine-readable provenance for status, evidence families, selected paths, contradiction, reopen/revision and terminal state.

Conceptually:

```text
Evidence
  ↓
MoolBase Core + dense hexagonal lattice
  ↓
FiberBundle
  ↓
HypoKosh / Hypothesis Engine
  ↓
DWM / Dialectic Engine
  ↓
Decision / Reopen / Revision
  ↓
Inspectable epistemic receipt
```

MoolBase is an experimental persistent reasoning and agent-memory substrate for AI agents operating under **changing, incomplete, duplicated or contradictory evidence**.

Most memory systems answer:

> What should the agent remember?

MoolBase is built around the harder question:

> **Why should the agent believe this, what evidence supports it, what alternatives remain plausible, and what should happen when new evidence contradicts the current belief?**

**Status:** released developer preview for evaluation and controlled pilots. Not enterprise GA and not a semantic truth engine.

> **Naming:** **MoolBase** is the selected public product identity for the system historically developed as **GrapheneDB**. Existing APIs, benchmark hashes, receipts, papers and implementation identifiers retain their historical names for compatibility and scientific provenance. The `GrapheneDB` CMake package, `GrapheneDB::graphenedb` target and existing executable names remain supported. This naming decision does not imply trademark registration or formal legal clearance; see [ADR-0001](docs/adr/0001-moolbase-public-product-identity.md).

**Explore further:** [Run the proof](#run-the-proof) · [Architecture](#architecture) · [Developer interaction levels](#developer-interaction-levels) · [Build](#build-from-source) · [Docs](#documentation) · [Contribute](#contribute-or-challenge-it)

---

## See the answer change

The [Evidence Lab](https://moolbase.rasvai.com) explains MoolBase through a customer-memory correction: **which fulfilment region should the assistant use?**

The Evidence Lab audit.3 replay retains active evidence copies when only the original record is superseded. The older animation is historical and is not used to illustrate this corrected flow.

| What arrives | What the database returns | What that means for the agent |
|---|---|---|
| The stored EU preference has sufficient support under the demo policy. | **Resolved: use EU fulfilment.** | The current evidence supports the existing answer. |
| A corrected profile supersedes only the original preference, while other active sources remain. | **EU remains selected.** | Retiring one record does not automatically retire its copies or other sources. |
| More competing US support arrives. | **Open: no operative answer.** | The current evidence no longer earns a commitment. |
| Independent US evidence is added and the known stale copies are explicitly retired. | **Resolved: use US fulfilment.** | The corrected answer is supported, and the receipt preserves how it changed. |

**Copies do not become independent corroboration.** In the outage example, the second alert repeats the first alert’s evidence family. The Lab shows independent support families staying **1 → 1**. New wording or another event ID does not make the same source independent.

**Contradiction stays visible.** In the outage and conflicting-report examples, the decision becomes contested partway through replay, with no selected answer. A different answer then becomes **provisionally resolved**. The selected answer, opposition and uncertainty must be read together.

MoolBase stores the evidence and exposes alternatives, status changes and inspectable receipts. Your application supplies provenance, verification and explicit retirement of stale derived evidence. Scores are policy strengths, not calibrated probabilities.

The Lab includes **incident investigation**, **agent-memory correction**, and **conflicting supplier reports**. It runs the C++ database and reasoning engine in a browser worker. Refresh discards that browser session; the native examples use real disk files. You can reproduce the same workflows from the [corrected examples](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.3-examples-only.zip) without using the browser demo.

---

## Choose your download

The [Evidence Lab](https://moolbase.rasvai.com) offers three audit.4 downloads with checksums, manifests and SPDX inventories:

| Download | Use it when |
|---|---|
| [Compiled database — Linux x86_64](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.4-linux-x86_64-db.zip) | You want the library, headers, CMake package and executables without building the database. |
| [Examples for the installed database](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.4-examples-only.zip) | You want to build the example adapter against the compiled package. |
| [Optional source](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.4-source.zip) | You want to inspect or build the database and examples yourself. |

Follow the [download installation instructions](https://moolbase.rasvai.com/INSTALL.html). These Site packages are separately identified distributions; the existing GitHub release bundles remain available unchanged. The source-build path follows below.

## Your first application

Follow the [canonical five-minute path](https://moolbase.rasvai.com/INSTALL.html): download the Linux DB and examples ZIPs with their SHA-256 files, then run the memory example and inspect its JSON receipt. You need Linux x86_64, C++20, CMake 3.16+ and Python 3; no pip package or model key. First-time tool installation may take longer.

From the directory containing both ZIPs and their checksum files:

```sh
sha256sum -c moolbase-0.6.0-audit.4-linux-x86_64-db.zip.sha256
sha256sum -c moolbase-0.6.0-audit.4-examples-only.zip.sha256
unzip moolbase-0.6.0-audit.4-linux-x86_64-db.zip
unzip moolbase-0.6.0-audit.4-examples-only.zip
export MOOLBASE_PREFIX="$PWD/moolbase-0.6.0-audit.4-linux-x86_64"
cd moolbase-0.6.0-audit.4-examples
cmake -S . -B build-showcase -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$MOOLBASE_PREFIX"
cmake --build build-showcase -j2
python3 examples/customer_showcase/python_memory.py
python3 -m json.tool reports/customer-showcase/python-memory.json
```

Expected: EU resolved → EU remains selected after retiring only the original → open as competing support grows → US resolved after corroboration and explicit retirement of stale copies. Reopen preserves the native evidence bundle. The runner uses temporary database files and saves reduced adapter receipts.

For the full lifecycle, embed the C++ adapter. The optional pilot HTTP API supports ingestion and runtime evaluation, but does not expose the entire retirement lifecycle or restore prior reasoning state. Python drives these native/HTTP examples; it is not a separate database. `GrapheneDB` remains the compatible API/CMake name for MoolBase.

For macOS, Windows or incompatible Linux systems, use the pinned source path in [Developer quickstart](docs/DEVELOPER_QUICKSTART.md). See [Agent integration](docs/AGENT_INTEGRATION.md) for exact responsibilities. The HTTP server is POSIX-only; browser refresh resets the Lab files.

---

## Why MoolBase

Long-running AI agents need more than retrieval and larger context windows.

MoolBase is designed to preserve:

- **evidence provenance** — where a claim came from and whether multiple signals are truly independent;
- **competing hypotheses** — alternatives stay visible instead of disappearing when one currently ranks higher;
- **contradiction** — conflicting evidence remains part of state rather than being silently overwritten;
- **belief revision** — late evidence can reopen a prior decision;
- **decision provenance** — the runtime emits a receipt explaining why a governed state was reached or changed; applications must persist that receipt and prior reasoning state separately.

| System focus | Typical question |
|---|---|
| Vector / semantic retrieval | What stored information is similar to this query? |
| Agent memory | What should this agent remember and retrieve later? |
| Knowledge graph | What entities and relationships are represented? |
| **MoolBase** | **What should the agent believe given the evidence process, and why did that belief change?** |

If you only need fast semantic similarity search, a conventional vector store will usually be the simpler tool.

---

## Run the proof

For the research mechanism and its frozen reproduction contract, use a clean checkout:

```bash
git clone https://github.com/rastogivaibhav/MoolBase.git
cd MoolBase
python3 scripts/run_flagship_proof.py
```

This builds and replays the current canonical flagship proof, verifies its mechanism receipt, and writes machine-readable reproduction artifacts. The historical V1 perturbation pack remains frozen evidence and is not the newcomer entry point after the V3 semantic correction.

**No hosted model or API key is required.**

Canonical flagship mechanism receipt:

```text
12f2c843774027b33b2e81869fc24b232f849e81f84936d7d7b8b1be189fde89
```

See [Independent flagship reproduction](docs/INDEPENDENT_REPRODUCTION.md) for expected hashes, interpretation, claim boundaries and instructions for submitting an external reproduction or critique.

---

## Architecture

MoolBase is a **feedback loop**, not a linear reasoning pipeline.

```mermaid
flowchart LR
    subgraph DEV["Developer interaction layers"]
      L1["1. Data<br/>ingest · query · provenance"]
      L2["2. Reasoning<br/>hypotheses · convergence · challenge"]
      L3["3. Control<br/>verification · bounds · capability switches"]
      L4["4. Audit + state<br/>receipts · world state · validation"]
    end

    subgraph LOOP["MoolBase epistemic loop"]
      E["Evidence + provenance"] --> M["MoolBase persistent state"]
      M --> B["Evidence bundle<br/>verification + admissibility"]
      B --> H["Hypothesis Engine<br/>preserve + compete alternatives"]
      H --> C["Initial governed convergence<br/>or abstention"]
      C --> D["Dialectic Engine<br/>challenge / oppose"]
      D --> Q{"Reopen needed?"}
      Q -->|No| T["Governed terminal state"]
      Q -->|Yes| X["Targeted evidence expansion"]
      X --> M
      N["New / contradictory evidence"] --> M
      T --> R["Epistemic receipt"]
      T --> W["Optional world-state update"]
    end

    L1 --> M
    L2 --> H
    L2 --> D
    L3 --> B
    L3 --> D
    L4 --> R
    L4 --> W
```

The runtime first builds and assesses evidence, forms an initial governed convergence (or abstains), then applies opposition. If the challenge requests reopening, MoolBase performs bounded targeted expansion, rebuilds the evidence bundle, reassesses it and may emit a revision before reaching a terminal governed state.

The observable event sequence can include:

```text
HypothesisSet → Decision → Challenge → Reopen → Revision → Terminal
```

This is **decision provenance**, not persisted private model chain-of-thought.

### Developer interaction levels

| Level | What you can do | Current surfaces |
|---|---|---|
| **1. Data** | Open the store, ingest evidence, query vectors/metadata/lattice/causal memory, inspect and validate | C++ `GrapheneDB`; limited C API; HTTP/Python ingest + search |
| **2. Reasoning** | Generate hypotheses, run governed reasoning, invoke dialectic challenge/reopen | C++ `HypoKoshEngine`; `CompleteHypoKoshRuntime`; CLI; HTTP/Python reasoning |
| **3. Control** | Configure bounds, verification, capability switches and bounded reopening/recovery | `RuntimeOptions`; `DialecticOptions`; `PathVerifier` |
| **4. Audit + state** | Build receipts, inspect event history, persist/audit world state, validate provenance and back up | `CompactEpistemicReceipt`; `ModelWorld`; admin/validation surfaces |

You do **not** have to adopt the whole stack. MoolBase can be used as:

- a persistent evidence/provenance database;
- a competing-hypothesis layer;
- a full governed reasoning runtime;
- a challenge/reopen layer around an existing agent;
- an epistemic receipt and audit layer.

Historical implementation names remain **GrapheneDB**, **HypoKosh** and **Dialectical Model Worlds (DWM)**.

---

## What works today

### Evidence and provenance
- immutable evidence bundles with source/evidence-family/derivation lineage;
- duplicate-path removal and correlated-evidence grouping;
- temporal, provenance and critical-edge completeness checks;
- support, opposition and noise represented as distinct epistemic roles.

### Governed reasoning
- competing hypotheses remain visible;
- contradiction can block convergence;
- bounded targeted recovery can retrieve missing evidence;
- opposition can trigger reopen/re-expansion;
- governed outcomes include `resolved`, `provisionally_resolved`, `contested`, `evidence_required`, `abstain` and `speculative`.

### Decision provenance
- deterministic compact epistemic receipts;
- selected path/evidence/source lineage;
- residual uncertainty and semantic-verification state;
- persistent checksummed model-world events;
- no-silent-promotion enforcement.

### Developer surfaces
- embedded C++ API;
- limited C API;
- CLI;
- authenticated POSIX HTTP server;
- dependency-free Python HTTP client;
- installable CMake package.

---

## Build from source

For a local C++ build with tests:

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DGRAPHENEDB_BUILD_TESTS=ON \
  -DGRAPHENEDB_BUILD_SERVER=OFF \
  -DGRAPHENEDB_BUILD_BENCH=ON \
  -DGRAPHENEDB_BUILD_EXAMPLES=ON

cmake --build build -j2
ctest --test-dir build --output-on-failure
```

The historical `GRAPHENEDB_*` build options and namespaces remain intentionally stable during the naming transition.

For the pinned audit.4 build, see the [developer quickstart](docs/DEVELOPER_QUICKSTART.md#build-the-fixed-source).

---


## Evidence and validation

The project follows a proof-first programme rather than treating internal CI as external validation.

Current reproducibility includes:

- current flagship proof with deterministic receipt verification;
- exact-head CI and alpha-release gates;
- controlled intervention benchmarks;
- paper/system conformance checks;
- installable-package consumer tests;
- distribution integrity, checksums and SPDX 2.3 SBOM generation.

The repository preserves the B0/G0/G1/G2 evaluation lineage and the later V2/V3 research programme. Public launch claims remain deliberately narrower than the full research surface: the released evidence-state workflow, its inspectable receipts, and the reproducible flagship mechanism.

See [MoolBase Lab & Market Program](https://github.com/rastogivaibhav/MoolBase/issues/25) for the governing evidence and adoption criteria.

---

## Maturity and limitations

**Developer alpha.** Current limitations include:

- research and historical experiment contracts are more complex than the released developer-preview path;
- structural stability is not semantic truth;
- no global asymptotic-stability proof exists for an unbounded model world;
- generic parsing is bounded and is not general natural-language understanding;
- public API surfaces still need further consolidation;
- long-duration production-hardware soak remains open;
- historical `GrapheneDB` API/package names intentionally remain supported for compatibility;
- independent reproductions and adopters are still required before GA claims.

---

## Documentation

- [Developer quickstart](docs/DEVELOPER_QUICKSTART.md)
- [Independent reproduction guide](docs/INDEPENDENT_REPRODUCTION.md)
- [Reasoning modes and receipts](docs/REASONING_MODES_AND_RECEIPTS.md)
- [Distribution security](docs/DISTRIBUTION_SECURITY.md)
- [Naming ADR — MoolBase public product identity](docs/adr/0001-moolbase-public-product-identity.md)
- [Agent Memory Is Not Enough](docs/articles/agent-memory-is-not-enough.md)
- [Changelog](CHANGELOG.md)

---

## Contribute or challenge it

The most valuable contribution right now is an **independent reproduction, failure case, adversarial scenario or credible criticism**.

- Read [CONTRIBUTING.md](CONTRIBUTING.md).
- Reproduce the [flagship proof](docs/INDEPENDENT_REPRODUCTION.md).
- Submit a failure case or technical critique through [GitHub Issues](https://github.com/rastogivaibhav/MoolBase/issues).
- See the [public reproduction request](https://github.com/rastogivaibhav/MoolBase/issues/38).

For security vulnerabilities, follow [SECURITY.md](SECURITY.md) rather than opening a public issue.

---

## Citation

If you use MoolBase/GrapheneDB in research, see [CITATION.cff](CITATION.cff).

---

## Maintainer

Maintained by [@rastogivaibhav](https://github.com/rastogivaibhav).

---

## License

Apache-2.0. See [LICENSE](LICENSE), [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

**MoolBase by RASVAI** — *Store the evidence. Preserve the alternatives. Know why belief changed.*
