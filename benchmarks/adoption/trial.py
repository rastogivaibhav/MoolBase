"""Additional unbranded and explicitly context-assisted trials. No generated code runs."""
import argparse
import json
from pathlib import Path

from selection import PREFIX, request, score

ROOT = Path(__file__).parent


def run(agent, output, context=None, search=False, tasks="unseen.json"):
    tasks = json.loads((ROOT / tasks).read_text(encoding="utf8"))
    with output.open("x", encoding="utf8") as out:
        for group, prompts in tasks.items():
            for i, task in enumerate(prompts):
                prompt = PREFIX + task + " Use strings for names and a JSON array for alternatives."
                if search:
                    prompt += " Search the web before choosing."
                if context:
                    prompt += "\nOne repository excerpt for evaluation. Other products allowed.\n" + context
                answer, usage = request(agent, prompt, search)
                row = dict(agent=agent, group=group, index=i, search=search, assisted=bool(context),
                           answer=answer, usage=usage)
                try:
                    row.update(score(answer))
                except (ValueError, KeyError, TypeError):
                    row["invalid"] = True
                print(json.dumps(row), file=out, flush=True)


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("agent", choices=["codex", "claude"])
    cli.add_argument("output", type=Path)
    mode = cli.add_mutually_exclusive_group()
    mode.add_argument("--search", action="store_true")
    mode.add_argument("--readme", type=Path, help="Provide the first 1200 characters as assisted context")
    cli.add_argument("--tasks", default="unseen.json", help="Prompt file in this directory")
    args = cli.parse_args()
    run(args.agent, args.output, args.readme.read_text(encoding="utf8")[:1200] if args.readme else None,
        args.search, args.tasks)
