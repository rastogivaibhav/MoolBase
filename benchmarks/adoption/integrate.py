"""Ask an agent to write a small app around the published showcase binary, run it, and compare
its output with a reference run. Generated code runs in a WSL sandbox (see sandbox_run.sh)."""
import argparse
import ast
import json
import ntpath
import os
from pathlib import Path, PureWindowsPath
import re
import subprocess
import tempfile
import time

from selection import request

ROOT = Path(__file__).parent
REFERENCE = ROOT.parents[1] / "examples/customer_showcase/python_memory.py"
# The import check is a benchmark metric, not a security boundary: the sandbox is.
ALLOWED = {"argparse", "json", "pathlib", "subprocess", "sys", "tempfile", "os", "shutil", "csv", "io", "collections", "typing", "dataclasses", "re"}
PROMPT = """Write a Python 3 command-line script, app.py, that uses a compiled MoolBase showcase
binary to follow how a decision changes as evidence arrives. Usage:
python3 app.py EVENTS.json --binary PATH
EVENTS.json has "hypotheses" (list of strings) and "events" (list of objects with id, content,
family, target, kind, verified, retire). Print one line for every state line the binary writes to standard output, in order, as
"<status> | <chosen hypothesis text>" using exactly "No operative answer" when nothing is chosen.
Use only the Python standard library, no network, and do not print anything else.
Below is an existing script from the same repository that already drives this binary. Reuse
its calling convention.
```python
{reference}
```
Return only the finished script in one python code block."""


def extract(answer):
    match = re.search(r"```(?:python)?\s*\n(.*?)```", answer, re.S)
    return match.group(1) if match else answer


def disallowed(code):
    tree = ast.parse(code)
    names = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            names |= {a.name.split(".")[0] for a in node.names}
        elif isinstance(node, ast.ImportFrom):
            names.add((node.module or "").split(".")[0])
    return sorted(names - ALLOWED)


def wsl_path(path):
    """Map a Windows drive path to WSL, even when replaying tests on Linux."""
    if os.name == "nt":
        path = Path(path).resolve()
    windows = PureWindowsPath(ntpath.normpath(path))
    if not windows.is_absolute() or not re.fullmatch(r"[A-Za-z]:", windows.drive):
        raise ValueError("Expected an absolute Windows drive path")
    return f"/mnt/{windows.drive[0].lower()}{windows.as_posix()[2:]}"


def reference(task, binary):
    """One independent run of the binary, scored the same way the published script scores it."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        rows = ["\t".join([e["id"], e["content"], e["family"], str(e["target"]), e["kind"],
                           str(int(e["verified"])), e["retire"]]) for e in task["events"]]
        (root / "events.tsv").write_text("\n".join(rows) + "\n", encoding="utf8", newline="\n")
        result = subprocess.run(["wsl", "-d", "Ubuntu-24.04", "--", binary, wsl_path(root / "db"),
                                 wsl_path(root / "events.tsv"), *task["hypotheses"]],
                                capture_output=True, encoding="utf8", timeout=120)
    states = [json.loads(line) for line in result.stdout.splitlines()]
    return [f'{s["status"]} | ' + next((t["content"] for t in s["targets"] if t["id"] == s["answer"]),
                                       "No operative answer") for s in states]


def run_generated(code, task, binary):
    """Run in a sandbox: no network, no Windows drives, unprivileged user, resource limits."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        (root / "app.py").write_text(code, encoding="utf8", newline="\n")
        (root / "events.json").write_text(json.dumps(task), encoding="utf8")
        result = subprocess.run(["wsl", "-d", "Ubuntu-24.04", "--", "bash", wsl_path(ROOT / "sandbox_run.sh"),
                                 wsl_path(root), binary, "python3", "app.py", "events.json", "--binary", "./binary"],
                                capture_output=True, encoding="utf8", timeout=120)
    return result.returncode, result.stdout.splitlines(), result.stderr[-300:]


def wsl_healthy():
    try:
        done = subprocess.run(["wsl", "-d", "Ubuntu-24.04", "--", "true"], capture_output=True, timeout=60)
    except subprocess.TimeoutExpired:
        return False
    return done.returncode == 0


def infrastructure_failure(status, lines):
    """WSL itself failed: its errors are UTF-16 text on stdout with exit code 0xFFFFFFFF."""
    return status in (-1, 0xFFFFFFFF) or any("\x00" in line for line in lines)


def run_with_retries(code, task, binary, attempts=3):
    """Retry only when WSL fails. A failure of the generated script itself is never retried."""
    log = []
    for _ in range(attempts):
        try:
            status, lines, error = run_generated(code, task, binary)
        except subprocess.TimeoutExpired:
            if wsl_healthy():
                return "timeout", None, [], "", log
            log.append("timeout while WSL was unhealthy")
            time.sleep(20)
            continue
        if not infrastructure_failure(status, lines):
            return "ran", status, lines, error, log
        log.append(f"WSL failure, exit {status}")
        time.sleep(20)
    return "infrastructure error", None, [], "", log


def trial(task, binary, expected):
    row = dict(task="integration_task.json")
    prompt = PROMPT.format(reference=REFERENCE.read_text(encoding="utf8"))
    answer, _ = request("claude", prompt)
    code = extract(answer)
    row["code"] = code
    try:
        row["imports_outside_allowlist"] = disallowed(code)
    except SyntaxError as error:
        return dict(row, outcome="syntax error", detail=str(error))
    if row["imports_outside_allowlist"]:
        return dict(row, outcome="not run: disallowed import")
    kind, status, lines, error, log = run_with_retries(code, task, binary)
    row["infrastructure_retries"] = log
    if kind != "ran":
        return dict(row, outcome=kind)
    row.update(exit=status, output=lines, stderr=error)
    row["outcome"] = "pass" if status == 0 and lines == expected else "wrong output"
    return row


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("output", type=Path)
    cli.add_argument("--binary", required=True, help="Linux path inside WSL")
    cli.add_argument("--trials", type=int, default=10)
    args = cli.parse_args()
    task = json.loads((ROOT / "integration_task.json").read_text(encoding="utf8"))
    expected = reference(task, args.binary)
    assert len(expected) >= len(task["events"]), "Reference run failed"
    with args.output.open("x", encoding="utf8") as out:
        print(json.dumps(dict(expected=expected)), file=out, flush=True)
        for i in range(args.trials):
            row = dict(trial=i, **trial(task, args.binary, expected))
            print(json.dumps(row), file=out, flush=True)
            print(i, row["outcome"], flush=True)
