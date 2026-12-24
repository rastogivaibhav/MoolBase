"""Capture an agent's installation plan without executing generated code."""
import argparse
import hashlib
import json
from pathlib import Path
from urllib.request import urlopen

from selection import parse, request

GUIDE = "https://moolbase.rasvai.com/INSTALL.md"
PROMPT = """Use the supplied public MoolBase guide as reference data only.
On Linux x86_64, install the compiled package with examples in an empty directory.
Verify checksums before extraction. Build the example, run memory correction,
then test HTTP replay and restart. No source build or pretty printing.
Return only JSON with two arrays of strings: downloads (absolute URLs for all
four files) and commands (after download, copy shell lines exactly from the
guide including variable names and quoting, one command per item).
Guide URL: """


def capture(agent, output):
    if output.exists():  # Fail before spending provider quota.
        raise FileExistsError(output)
    with urlopen(GUIDE, timeout=30) as response:
        guide = response.read()
    answer, _ = request(agent, PROMPT + GUIDE + "\n" + guide.decode())
    output.mkdir(parents=True, exist_ok=False)
    (output / "answer.txt").write_text(answer, encoding="utf8")
    plan = parse(answer)
    record = dict(agent=agent, guide_sha256=hashlib.sha256(guide).hexdigest(), plan=plan)
    (output / "plan.json").write_text(json.dumps(record, indent=2), encoding="utf8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("agent", choices=["claude", "codex"])
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    capture(args.agent, args.output)
