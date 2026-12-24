"""Drive the published audit.3 showcase binary. The adapter is examples/customer_showcase/engine.cpp."""
import json
from pathlib import Path
import subprocess
import tempfile

from common import view


def invoke(binary, events, hypotheses):
    """One process: create, apply every event, close, reopen. Returns (exit code, states, stderr)."""
    with tempfile.TemporaryDirectory() as temp:
        table = Path(temp) / "events.tsv"
        table.write_text("".join("\t".join(
            [e["id"], e["content"], e["family"], str(e["target"]), e["kind"],
             str(int(e["verified"])), e["retire"]]) + "\n" for e in events), encoding="utf-8")
        done = subprocess.run([str(binary), str(Path(temp) / "database"), str(table), *hypotheses],
                              capture_output=True, encoding="utf-8", timeout=180)
    return done.returncode, [json.loads(line) for line in done.stdout.splitlines()], done.stderr.strip()


def facts(state):
    ids = [t["id"] for t in state["targets"]]
    records = [dict(e, target=ids.index(e["target"])) for e in state["evidence"]]
    out = view(records, len(ids))
    # Support families are the engine's own count, not a recount of the adapter's records.
    out["support"] = [t["families"] for t in state["targets"]]
    out["answer"] = ids.index(state["answer"]) + 1 if state["answer"] else 0
    out["status"] = state["status"]
    return out
