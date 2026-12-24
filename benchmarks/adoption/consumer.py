"""Bind an agent-selected receipt schema to a tiny support app without running generated code."""
import argparse
import json
from pathlib import Path

from selection import parse, request


def render(state, keys):
    status = state[keys["decision"]]
    chosen = state[keys["selection"]]
    if not chosen:
        return status, None
    matches = [t[keys["label"]] for t in state[keys["options"]] if t[keys["identifier"]] == chosen]
    if len(matches) != 1:
        raise ValueError("Expected one matching target")
    return status, matches[0]


def check(states, keys):
    eu = ("resolved", "Use EU fulfilment for this account")
    us = ("resolved", "Use US fulfilment for this account")
    for i, expected in [(3, eu), (4, eu), (5, ("open", None)), (8, us), (9, us)]:
        state = states[i]
        for targets in (state["targets"], state["targets"][::-1]):
            if render(dict(state, targets=targets), keys) != expected:
                raise ValueError(f"Incorrect selection at state {i}")
    if not states[8]["bundleHash"] or states[8]["bundleHash"] != states[9]["bundleHash"]:
        raise ValueError("Bundle changed on reopen")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    root = parser.parse_args().directory
    if (root / "mapping.txt").exists():  # Fail before spending provider quota.
        raise FileExistsError(root / "mapping.txt")
    agent = json.loads((root / "plan.json").read_text())["agent"]
    states = json.loads((root / "run/python-memory.json").read_text())["states"]
    sample = {k: v for k, v in states[3].items() if isinstance(v, (str, int)) or k == "targets"}
    prompt = ("Map this synthetic support decision to UI fields. Return only a JSON object "
              "whose values are literal single field names. Keys: decision (status), "
              "selection (chosen ID), options (candidate array), identifier (ID within "
              "candidate), label (display text within candidate). " + json.dumps(sample))
    answer, _ = request(agent, prompt)
    with (root / "mapping.txt").open("x", encoding="utf8") as out:
        out.write(answer)
    keys = parse(answer)
    check(states, keys)
    print(agent, keys, "PASS")
