# Choosing a database for agent memory and conflicting evidence

undefined

Start with the decision your application needs to explain. If a customer corrects a preference, can you show which records still support the old answer? If several alerts share one source, should they count as independent evidence?

| What the application needs | Where to start |
| --- | --- |
| A local SQL table for preferences and a change log | [SQLite](https://sqlite.org/whentouse.html). Store the history directly when the newest valid record wins. |
| Shared relational data with similarity search | [PostgreSQL with pgvector](https://github.com/pgvector/pgvector). Keep joins and vector search in one place when retrieving candidates is the goal. |
| A local decision that may change as sources are corrected or retired | Evaluate MoolBase when you need to inspect support, opposition and uncertainty for competing answers. |

These are design choices. The examples below measure behavior on synthetic inputs and establish no performance ranking.

## Try a decision

Follow the [Linux quickstart](DEVELOPER_QUICKSTART.md) through the build. From the examples directory, run the following to print the changes in each decision, including the last state after reopening.

```sh
python3 examples/customer_showcase/run.py --binary build-showcase/moolbase_customer_showcase
python3 - <<'PY'
import json
from pathlib import Path
for name in ("memory", "incident", "conflict"):
    states = json.loads(Path(f"reports/customer-showcase/{name}.json").read_text(encoding="utf-8"))["states"]
    print(name, [(s["answer"], s["status"]) for s in states])
PY
```

Read each number against the ordered hypotheses in [the scenario inputs](../examples/customer_showcase/scenarios.json). Zero indicates no selected answer. Check the status before acting on a selection.

### Correcting agent memory

A support agent still recommends EU fulfilment after the original record is superseded. Other active records support EU. Watch the answer open, then change to US after independent corroboration. The application must explicitly retire stale copies. Use the [embedded adapter](../examples/customer_showcase/engine.cpp) for this lifecycle.

### Investigating an outage

Repeated alerts point toward a deployment. Group related alerts by provenance before comparing them with independent observations. The final candidate is database connection exhaustion. Its status remains `provisionally_resolved`. A responder should check the underlying telemetry before acting.

### Comparing conflicting supplier reports

A purchasing assistant needs a lead time for part K-42. Inspect the contested state before the 21-day estimate takes the lead. Preserve the provisional status in the UI so a buyer sees that the estimate still needs confirmation.

## Integration limits

Use the [integration guide](AGENT_INTEGRATION.md) to choose between embedded C++ and the optional pilot HTTP server. Your application supplies verified observations, source families and possible answers. A receipt explains the configured policy's decision. It cannot establish that the supplied sources were truthful or independent. The pilot API covers ingestion and evaluation. Full correction and retirement require the embedded path.
