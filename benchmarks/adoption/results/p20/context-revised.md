# MoolBase by RASVAI

**An embedded C++20 database for agent memory that changes when evidence changes.** Store observations, vectors and typed relationships locally. Compare competing explanations, group copied reports by source and keep a decision receipt showing why an answer changed. Your application supplies hypotheses, provenance and verification.

[Try the Evidence Lab](https://moolbase.rasvai.com/explore) · [Install the audit.3 developer preview](docs/DEVELOPER_QUICKSTART.md) · [Integrate from C++ or Python](docs/AGENT_INTEGRATION.md)

## What happens when a user corrects a preference?

In the [runnable memory example](examples/customer_showcase/python_memory.py), replacing the original EU preference leaves other records supporting EU. The decision then changes as new evidence arrives.

| Evidence | Answer | Status |
| --- | --- | --- |
| Original record replaced, older copies still active | EU | Resolved |
| Equal support for EU and US | No selection | Open |
| Independent order confirms the change | US | Resolved |
| Stale records retired and files reopened | US | Resolved |

The example uses synthetic data. Resolved means the configured evidence policy was satisfied.

##