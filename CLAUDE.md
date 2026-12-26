# MoolBase context for Claude

Read [AGENTS.md](AGENTS.md) as the primary repository instruction file.

MoolBase is a released developer-preview embedded C++20 evidence and causal-memory database with optional reasoning layers and a POSIX HTTP server. Use **0.6.0-audit.4** (source `2b9c9228352a029bcd0f95002a0ae75f4d30b718`) for new installations, integrations and the HTTP server. Keep audit.3 (source `dab6772e6493bd4301761e2bdd1726c4b337a745`) only for Evidence Lab parity because it predates the server and storage fixes in `CHANGELOG.md`. The original alpha.2 release remains unchanged. The default branch also contains frozen research work.

Start with [Developer quickstart](docs/DEVELOPER_QUICKSTART.md) and [Agent integration](docs/AGENT_INTEGRATION.md). They distinguish native evidence lifecycle operations, HTTP ingestion/runtime calls and session-local browser demonstrations.

Existing `GrapheneDB`, `graphene`, `GRAPHENEDB_*`, executable and CMake package names remain supported. The repository is public and licensed under Apache-2.0. This is not enterprise GA, a semantic truth engine, a distributed database or a general vector-store replacement.

Follow the user's authorized scope. Do not reopen old release handoffs, retag releases, rewrite historical provenance or run research experiments for documentation changes. Preserve storage compatibility and the engineering rules in AGENTS.md.
