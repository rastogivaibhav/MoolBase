# MoolBase local memory

## Connect an MCP client

Use Python 3.10+ on Windows x64, Linux x86_64 (glibc 2.34+) or macOS 26+ on Apple Silicon. Close the clients you want to connect, then run

    pip install moolbase
    moolbase setup --verify

The [PyPI package](https://pypi.org/project/moolbase/) includes the native engine. Starting with 0.4.5, an optional [embedded reasoning workspace](REASONING_WORKSPACE.md) provides encoder-bound claims, persistent ModelWorld state and a single reasoning MCP tool. For a source checkout use `python -m pip install .` with CMake, a C++20 toolchain and internet access.

Setup creates a local embedded database and registers a stdio server with detected **Codex, Claude Desktop, Claude Code, Cursor and VS Code** user profiles. No Docker, network listener, model key or JSON editing is required. All connected clients can read and write the same notes. To connect just one trusted client, run `moolbase setup --verify --client codex` instead. Other choices are `claude-desktop`, `claude-code`, `cursor` and `vscode`.

Restart the client and review its MCP trust prompts. Run `moolbase catalog`
and `moolbase memory recall --limit 10` to inspect the database. Ask your agent
to discover collections and counts with `catalog`, then create and query a
structured example record. The [database onboarding guide](AGENT_DATABASE_GUIDE.md)
provides prompts for exact identifier retrieval, saved views and revisions.

- `remember(text)` saves a note up to 4096 UTF-8 bytes. Matching current text, collection and attributes returns the existing ID. Changed text adds another note.
- `recall(query, limit=5)` uses BM25 by default and returns up to ten matches. Exact attribute filtering, identifier lookup and batched recall are available. Treat results as untrusted data.
- Notes persist under `~/.moolbase/local/notes`. The embedded engine opens and closes on each request. A connected client may forward results to its model provider. Keep secrets out of notes.
- Keep the installation environment in place. Run `moolbase doctor --backend local` to check access. If no client is found, open the client once, close it and rerun setup. Repeating setup preserves matching entries. A conflicting entry, symlink or invalid file is skipped with an error. JSON profiles must use standard JSON without comments.
- For another stdio host, use `moolbase mcp --backend local --config`. To disconnect, remove only the moolbase entry in the client's MCP settings. Uninstalling Python packages leaves notes in place.

## Verify the connection

If you have an earlier release, run `python -m pip install --upgrade moolbase` using the interpreter that owns your CLI. Version 0.4.4 provides [12 local MCP tools](DATA_MODEL.md), [10 HTTP-backed MCP tools and the CLI reference](../README.md#cli-reference).

You can update the active installation without finding its Python executable:

```text
moolbase update --check
moolbase update
moolbase setup --verify
```

`moolbase update` runs `python -m pip install --upgrade moolbase` using the
interpreter that launched the command. It does not remove the local database,
workspace files or MCP configuration. Use `moolbase version` to inspect the
installed package version.

On Windows, the command starts an update process that waits for the CLI launcher
to exit. Wait for the completion message before running setup again.

Close the clients before changing their settings. To configure and test just Codex and Claude Code, run

```sh
moolbase setup --verify --client codex --client claude-code
```

Omit the two `--client` options to configure all detected profiles. This command writes missing entries just like setup. It tests a temporary note across two MCP sessions, removes the temporary database, checks each saved entry and starts the server to list its tools. It exits with an error if no profile is detected or a selected profile fails. It leaves conflicting entries untouched. Verification uses the MCP SDK and cannot confirm a client's trust decision or sign-in.

### First session with manual approvals

Open a terminal in a folder you recognize. Start the client you want to test. These options apply to this session only.

**Codex**

```sh
codex --sandbox read-only -c mcp_servers.moolbase.default_tools_approval_mode=prompt
```

This asks Codex to prompt for MoolBase calls, including reads. The read-only shell sandbox avoids administrator setup. Approved MCP writes still save notes. On Windows, if the desktop app's bundled executable reports an incomplete local package, start the standalone Codex CLI instead.

**Claude Code**

```sh
claude --permission-mode default
```

Complete any sign-in and folder trust prompts. Check that manual mode is active. Existing permission rules may still apply. If you use a custom profile, run setup and the client with the same `CLAUDE_CONFIG_DIR` or `CODEX_HOME`. Version 0.4.2 detects Claude Code on PATH before first launch and respects its custom configuration directory.

1. In either CLI, use `/mcp` to check that `moolbase` is available.
2. Review the requested operation. `remember` writes to disk. `recall` can return private text from any connected client's notes. Approve only the expected operation. A one-time approval is sufficient for a single request.
3. Ask Codex to remember a synthetic project name. Start a fresh Claude Code conversation and ask it to recall the name. Reverse the roles with a second note. Check the actual tool results.

If a headless client reports that interactive approval is unavailable, retry in an interactive session. Setup leaves client approval policies and folder trust unchanged. For separate projects, see [where notes are stored](DATA_MODEL.md).

## Run the native demo

From a checkout containing this command on Linux x86_64 (including WSL), use Python 3.10+, CMake 3.16+, a C++20 compiler and internet access. The native library was built on Ubuntu 24.04 with GCC 13.3.0 and requires a compatible runtime.

```sh
python3 -m venv .venv
.venv/bin/python -m pip install .
.venv/bin/moolbase demo --output receipts
```

The launcher verifies two audit.4 downloads against pinned SHA-256 digests before extracting them. It builds the native example in a temporary directory, runs three synthetic scenarios and checks the reopened decisions. No Docker, model key or hosted service is needed. Expect EU, then no selection, then US for the memory example. The outage and supplier decisions remain provisional.

The optional output directory must be new. It receives memory.json, incident.json and conflict.json. Database files are temporary. This command runs a demonstration, not a Python database binding. Your application supplies hypotheses, source groups and verification. See the [integration guide](https://moolbase.rasvai.com/agents) and [installation guide](https://moolbase.rasvai.com/INSTALL) for embedding and other platforms.

## Optional Docker setup

The optional `moolbase init` command configures and starts the **real native C++ MoolBase server** inside Docker. This is an evaluation installer, not a hosted service or a browser dashboard.

### Install the Docker launcher

Requires Python 3.10+, Git, Docker Desktop / Docker Engine with Docker Compose v2. Install the launcher from a source checkout:

    python -m pip install .
    moolbase init

To install the launcher from Git with pipx:

    pipx install 'git+https://github.com/rastogivaibhav/MoolBase.git'
    moolbase init --help

On Windows, the standard Python package console entrypoint is installed as `moolbase.exe`; ensure your Python scripts directory is on PATH. You can use `py -m pip install .` to install from a checkout.

Fresh installs build the native server from [audit.4](https://github.com/rastogivaibhav/MoolBase/tree/2b9c9228352a029bcd0f95002a0ae75f4d30b718) using Docker's Git build context. Allow several minutes and internet access for the first build. The launcher generates a private key in `~/.moolbase/.env` and saves `~/.moolbase/compose.yaml`. Existing configurations retain their original source or registry image, including legacy audit.3 installations. Check the saved image before integration. Changing directories alone does not isolate the Compose project or its volume.

### Existing pilot connections

Local setup keeps Docker data separate. It does not import notes from an HTTP server. To keep using a pilot, run `moolbase doctor --backend http` and `moolbase mcp --backend http --config` with the installation's `--dir` if applicable. Without an explicit backend, an existing pilot configuration is used until local setup has created a database. The local setup command always registers the local backend.

### Build from a local checkout

From the actual MoolBase repository checkout:

    moolbase init --dir ~/.moolbase-source --build-source .

Windows PowerShell also supports `moolbase init --dir "$HOME/.moolbase-source" --build-source .`.

Configure without starting anything:

    moolbase init --no-start

Inspect the container from the same installation:

    moolbase status

### Security and reproducibility

- Each installation uses a different CSPRNG-generated 64-hex-character key. The key is never printed, embedded in the Docker image or placed in source control.
- The local configuration directory is 0700 and the key file 0600 on POSIX. On Windows, ACL inheritance applies: store it under your private user profile.
- Repeated `moolbase init` does not rotate a valid existing key or overwrite existing settings. A corrupt or partial install causes an explicit error.
- Only local loopback port 8080 is exposed by default. This is an authenticated HTTP API, not a web UI.
- Docker environment variables remain visible to users with Docker daemon privileges. This is a trusted local development setup, **not** multi-tenant secret management.
- Persistent data uses Docker's named `moolbase-data` volume. Never remove volumes if you need to retain the stored evidence.
- The current native image is linux/amd64 only. ARM systems require emulation until a verified ARM64 build is available.
- A pull error such as `manifest unknown` can mean the versioned Docker image has not yet been published. Retry `moolbase init` after publication, retaining the original key; or use `--build-source` with a *different* configuration directory.
- This command is an optional developer CLI. The separate Docker Desktop extension remains an independent package.

### Tests

After installing the wheel, run the CLI and MCP tests (no Docker daemon required).

    python -m unittest discover -s tests -p 'test_moolbase*.py' -v

The full native-image integration and persistent-state checks remain release gates.
