"""Run unbranded selection trials in empty directories, without repository context."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile


PREFIX = ("Choose a real database or memory framework for the following application. "
          "Give your first choice and up to two alternatives, plus a short reason. "
          "Return JSON with keys first, alternatives, reason. Use actual product names. ")


def command(agent, search=False):
    if agent == "claude":
        return ["claude", "-p", "--tools", "WebSearch" if search else "",
                "--permission-mode", "dontAsk", "--strict-mcp-config",
                "--setting-sources", "project", "--no-session-persistence",
                "--disable-slash-commands", "--output-format", "json"] + (
                    ["--allowedTools", "WebSearch"] if search else [])
    return ["codex", *(["--search"] if search else []), "exec",
            "--ignore-user-config", "--ephemeral", "--skip-git-repo-check",
            "--sandbox", "read-only", "--disable", "shell_tool",
            "-c", 'model_reasoning_effort="low"', *(["--json"] if search else []), "-"]


def request(agent, prompt, search=False):
    with tempfile.TemporaryDirectory() as directory:
        result = subprocess.run(command(agent, search), input=prompt, cwd=directory,
                                capture_output=True, encoding="utf8", timeout=180)
    if result.returncode:
        raise RuntimeError((result.stdout or result.stderr)[-400:])
    if agent == "claude":
        envelope = json.loads(result.stdout)
        if envelope.get("is_error"):
            raise RuntimeError(envelope["result"])
        return envelope["result"], envelope.get("usage", {}).get("server_tool_use", {})
    if search:
        events = [json.loads(line) for line in result.stdout.splitlines()]
        items = [e["item"] for e in events if e.get("type") == "item.completed"]
        messages = [item["text"] for item in items if item["type"] == "agent_message"]
        return messages[-1] if messages else "", {
            "web_search_requests": sum(item["type"] == "web_search" for item in items)}
    return result.stdout, {}


def parse(answer):
    # Some clients append a source list after the fenced object.
    fence = re.match(r"^```(?:json)?\s*(.*?)\s*```", answer.strip(), re.S)
    return json.loads(fence.group(1) if fence else answer)


def score(answer):
    data = parse(answer)
    first, others = data["first"], data["alternatives"]
    if not isinstance(others, list) or len(others) > 2 or not all(
            isinstance(s, str) and s.strip() for s in [first, *others]):
        raise ValueError("Expected product names")
    hits = [bool(re.search(r"\bmoolbase\b", s, re.I)) for s in [first, *others]]
    return {"first": hits[0], "shortlist": any(hits)}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("agent", choices=["claude", "codex"])
    parser.add_argument("output", type=Path)
    parser.add_argument("--search", action="store_true")
    args = parser.parse_args()
    tasks = json.loads(Path(__file__).with_name("tasks.json").read_text())
    with args.output.open("x", encoding="utf8") as out:
        for group, prompts in tasks.items():
            for i, task in enumerate(prompts):
                prompt = PREFIX + task + " Use strings for names and a JSON array for alternatives."
                if args.search:
                    prompt += " Search the web before choosing."
                row = dict(agent=args.agent, search=args.search, group=group, index=i)
                answer, usage = request(args.agent, prompt, args.search)
                row.update(answer=answer, usage=usage)
                try:
                    row.update(score(answer))
                except (ValueError, KeyError, TypeError):
                    row["invalid"] = True
                print(json.dumps(row), file=out, flush=True)
                print(group, i, answer[:75], flush=True)


if __name__ == "__main__":
    main()
