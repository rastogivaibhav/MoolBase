"""Backup, validation and portable export for the local store."""
from __future__ import annotations

import json
import os
from pathlib import Path

from .cli import DEFAULT_HOME, SetupError
from .local import LocalMemory


def run(args):
    home = (args.dir or DEFAULT_HOME / "local").expanduser().absolute()
    memory = LocalMemory(home)
    if args.command == "backup":
        result = memory.backup(args.destination)
        print(f"Backed up {', '.join(result['workspaces']) or 'nothing'} to {result['destination']}")
    elif args.command == "validate":
        report = memory.validate(args.workspace)
        for item in report["workspaces"]:
            print(f"{item['workspace']}: {'ok' if item['valid'] else 'FAILED'}")
            if not item["valid"]:
                print(item["report"])
        if not report["valid"]:
            raise SetupError("Validation failed. Restore the workspace from a backup.")
    elif args.command == "export":
        path = args.file.expanduser()
        document = memory.export_data(args.workspace or "default")
        # The export holds every note: create it private and never overwrite.
        try:
            fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        except FileExistsError:
            raise SetupError("The export file already exists.") from None
        with os.fdopen(fd, "w", encoding="utf-8") as stream:
            json.dump(document, stream, ensure_ascii=False, indent=1)
        print(f"Exported {len(document['memories'])} memories to {path}")
    else:
        try:
            document = json.loads(Path(args.file).expanduser().read_text(encoding="utf-8"))
        except ValueError:
            raise SetupError("Not a MoolBase export file.") from None
        result = memory.import_data(document, args.workspace or "default")
        print(f"Imported {result['memories']} memories into workspace {result['workspace']}")
