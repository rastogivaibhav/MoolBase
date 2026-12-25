# Start with one example

**For your own application or the HTTP server, [build the fixed source](#build-the-fixed-source)** at `9e3b1e86d1a56c795c4e574a8f4da9e013d8c37c`.

**To try the examples or match this Lab, use the 0.6.0-audit.3 packages** below, whose source archive is `dab6772e6493bd4301761e2bdd1726c4b337a745`. The original `v0.6.0-alpha.2` release is historical and unchanged. This is a developer preview, not enterprise GA.

> **Known defects in the audit.3 packages.** They predate fixes to the server and storage engine. Concurrent HTTP requests can receive each other's results, JSON escapes are stored incorrectly, slow clients can block the server, and a database interrupted during a checkpoint can fail to open. The [changelog](../CHANGELOG.md) lists every fix. No fixed package has been published yet. The storage format is unchanged, so the fixed build opens audit.3 databases, but do not open one database with both versions at the same time.

**Download → run the memory example → inspect its receipt → integrate.** On a compatible Linux x86_64 machine with the tools below already installed, this is the five-minute path; first-time tool installation and compilation may take longer. No model key, pip package or repository clone is required.

## 1. Download

You need Linux x86_64, a C++20 compiler, CMake 3.16+, Python 3 and unzip. The compiled DB was built with GCC 13.3.0 on Ubuntu 24.04. For incompatible systems, macOS or Windows, use the optional source path below.

Save these four files into one empty directory:

- [Compiled DB ZIP](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.3-linux-x86_64-db.zip) and [its SHA-256 file](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.3-linux-x86_64-db.zip.sha256).
- [Examples ZIP](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.3-examples-only.zip) and [its SHA-256 file](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.3-examples-only.zip.sha256).

## 2. Run one example

Open a terminal in that directory:

```sh
sha256sum -c moolbase-0.6.0-audit.3-linux-x86_64-db.zip.sha256
sha256sum -c moolbase-0.6.0-audit.3-examples-only.zip.sha256
unzip moolbase-0.6.0-audit.3-linux-x86_64-db.zip
unzip moolbase-0.6.0-audit.3-examples-only.zip
export MOOLBASE_PREFIX="$PWD/moolbase-0.6.0-audit.3-linux-x86_64"
cd moolbase-0.6.0-audit.3-examples
cmake -S . -B build-showcase -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$MOOLBASE_PREFIX"
cmake --build build-showcase -j2
python3 examples/customer_showcase/python_memory.py
```

Expected: EU fulfilment is resolved initially. Superseding only the original record leaves EU selected because other active sources remain. More US support opens the result; independent corroboration selects US, and stale copies are explicitly retired. Reopening the native files preserves the evidence bundle. These are synthetic fixtures, not customer outcomes.

To check all three scenarios from the examples directory, run the bundled replay checks against the same binary.

```sh
python3 examples/customer_showcase/run.py --binary build-showcase/moolbase_customer_showcase
python3 examples/customer_showcase/verify.py build-showcase/moolbase_customer_showcase
```

Memory ends at `resolved`. The incident and conflicting reports end at `provisionally_resolved`. All three preserve the bundle after reopening.

## 3. Inspect the receipt

```sh
python3 -m json.tool reports/customer-showcase/python-memory.json
```

Read each state's `status`, `answer`, `targets`, `evidence`, `receipt` and `runtimeContract`. `answer` is a target ID, not a truth verdict. Compare supporting families and opposition; scores are policy strengths, not probabilities. `resolved` means the configured evidence policy was satisfied. The export is a reduced adapter receipt, not a complete native runtime receipt.

The runner uses temporary native database files and saves JSON receipts. Persistent applications choose their own data directory and separately persist and restore prior reasoning state.

## 4. Integrate

For your own application, [build the fixed source](#build-the-fixed-source) rather than linking the audit.3 package.

Start with the embedded C++ adapter for the complete correction/retirement flow. `MoolBase` is the product name; `GrapheneDB` is the compatible C++/CMake API name. Python in this example only drives the native executable.

```cmake
find_package(GrapheneDB CONFIG REQUIRED)
target_link_libraries(your_app PRIVATE GrapheneDB::graphenedb)
```

Read `examples/customer_showcase/engine.cpp` and the [minimal observation/receipt exchange](API_EXAMPLE.md). Applications supply targets, evidence roles, provenance families and verification. MoolBase does not infer those from prose or authenticate sources.

If HTTP fits your prototype, run the optional pilot example:

```sh
python3 examples/customer_showcase/python_http.py --server "$MOOLBASE_PREFIX/bin/graphenedb_server"
```

It starts an authenticated local server, ingests evidence through `/v1/extractions`, evaluates `/v1/reason/runtime` and checks evidence after a server restart. HTTP does not expose the complete correction/retirement lifecycle and does not restore prior reasoning state. It is not a shared hosted service or a published MCP server. See [integration details](AGENT_INTEGRATION.md).

## Optional source and other platforms

The [source ZIP](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.3-source.zip) contains the complete pinned source, including tests and historical validation fixtures. It is the audit.3 source, without the later fixes. Verify the ZIP against its [SHA-256 file](https://moolbase.rasvai.com/downloads/moolbase-0.6.0-audit.3-source.zip.sha256) with `sha256sum -c moolbase-0.6.0-audit.3-source.zip.sha256`. Extract it and build from its root.

```sh
cmake -S . -B build-showcase -DCMAKE_BUILD_TYPE=Release -DGRAPHENEDB_BUILD_TESTS=OFF -DGRAPHENEDB_BUILD_BENCH=OFF -DGRAPHENEDB_BUILD_SERVER=ON
cmake --build build-showcase --target moolbase_customer_showcase graphenedb_server -j2
python3 examples/customer_showcase/python_memory.py
```

On Windows, set `GRAPHENEDB_BUILD_SERVER=OFF`, build only `moolbase_customer_showcase`, and pass your executable path with `--binary` (for Visual Studio, normally `build-showcase/Release/moolbase_customer_showcase.exe`). HTTP is POSIX-only. No compiled macOS or Windows downloads are supplied here.

## Build identity and maturity

The DB ZIP includes the library, server, CLI, headers, CMake package and essential storage docs. The examples ZIP includes the native adapter and Python runners. Each ZIP has SHA-256, per-file manifest and SPDX inventory links in [Downloads](https://moolbase.rasvai.com/index.html#developer). These identify bytes and contents; they are not signatures, security scans or build attestations. Packages include Apache-2.0 and applicable notices.

The runtime was built from `f78640d11bc204a8571c1c31e58b6a0f4464880a`. The source archive includes additional example and verification changes at `dab6772e6493bd4301761e2bdd1726c4b337a745`. Historical release assets are unchanged. See [audit.3 notes](https://moolbase.rasvai.com/RELEASE_v0.6.0-audit.3.html), [capabilities](CAPABILITIES.md) and [validation boundaries](https://moolbase.rasvai.com/VALIDATION.html). Production-scale measurements and external customer outcomes are not established.

## Build the fixed source

```sh
git clone https://github.com/rastogivaibhav/MoolBase.git
cd MoolBase
git checkout 9e3b1e86d1a56c795c4e574a8f4da9e013d8c37c
cmake -S . -B build-showcase -DCMAKE_BUILD_TYPE=Release -DGRAPHENEDB_BUILD_TESTS=OFF -DGRAPHENEDB_BUILD_BENCH=OFF -DGRAPHENEDB_BUILD_SERVER=ON
cmake --build build-showcase --target moolbase_customer_showcase graphenedb_server -j2
python3 examples/customer_showcase/python_memory.py --binary build-showcase/moolbase_customer_showcase
python3 examples/customer_showcase/python_http.py --server build-showcase/graphenedb_server
```

On Windows, use the options described in [source and other platforms](#optional-source-and-other-platforms); the HTTP server is POSIX-only. For the exact audit.3 source instead, check out `dab6772e6493bd4301761e2bdd1726c4b337a745`.

For historical [audit.2 replay](RELEASE_v0.6.0-audit.2.md), check out `0f19727b80007e875dea62dca7ab50e281d008e6` and use matching audit.2 artifacts. Opposition handling differs between evaluations.
