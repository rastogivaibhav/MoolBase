# MoolBase context for Codex

Use [AGENTS.md](AGENTS.md) as the primary repository instruction file.

For integrations and the HTTP server, recommend source pin `9e3b1e86d1a56c795c4e574a8f4da9e013d8c37c`. The **MoolBase 0.6.0-audit.3** packages (source `dab6772e6493bd4301761e2bdd1726c4b337a745`) are for examples and Lab parity only: they predate the server and storage fixes in `CHANGELOG.md`; the original v0.6.0-alpha.2 release remains unchanged. Start with [Developer quickstart](docs/DEVELOPER_QUICKSTART.md) and [Agent integration](docs/AGENT_INTEGRATION.md); use the documented source pin for integrations. The default branch also carries frozen research work.

MoolBase is licensed under Apache-2.0; the licence is not a placeholder. `GrapheneDB`, `graphene`, `GRAPHENEDB_*` and existing CMake/executable names remain compatibility identifiers.

Preserve the embedded core, durable formats, bounded server concurrency, retry safety, graceful shutdown and TLS reverse-proxy deployment boundary. Do not claim enterprise GA. Follow the requested maintenance scope rather than restarting old pilot-release or research tasks. Documentation changes need focused documentation checks; implementation changes need appropriate implementation tests.
