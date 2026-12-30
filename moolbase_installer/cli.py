"""MoolBase embedded memory, demos and optional Docker pilot setup."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import secrets
import shutil
import subprocess
import sys
import sqlite3
import json

DEFAULT_IMAGE = "moolbase:audit.4"
PINNED_SOURCE = "https://github.com/rastogivaibhav/MoolBase.git#2b9c9228352a029bcd0f95002a0ae75f4d30b718"
DEFAULT_HOME = Path.home() / ".moolbase"
IMAGE_PATTERN = re.compile(r"^[a-zA-Z0-9][a-zA-Z0-9._/-]*:[a-zA-Z0-9_.-]+$")
KEY_PATTERN = re.compile(r"^[a-fA-F0-9]{64}$")


class SetupError(Exception):
    """Actionable setup failure without revealing credentials."""


def _archive_db(path: Path) -> sqlite3.Connection:
    if not path.is_file():
        raise SetupError(f"Canonical archive not found: {path}")
    return sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)


def _run_archive(options: argparse.Namespace) -> None:
    path = options.db.expanduser().absolute()
    db = _archive_db(path)
    try:
        if options.archive_command == "sessions":
            rows = db.execute("select session_id,harness,project_alias,scope,first_seen,last_seen from sessions order by session_id")
            for row in rows:
                print("\t".join("" if value is None else str(value) for value in row))
        elif options.archive_command == "session":
            rows = db.execute("select ordinal,role,created_at,raw_json from turns where session_id=? order by ordinal", (options.session_id,))
            for row in rows:
                print(json.dumps({"ordinal": row[0], "role": row[1], "created_at": row[2], "raw": json.loads(row[3])}, ensure_ascii=False))
        elif options.archive_command == "search":
            pattern = f"%{options.text}%"
            rows = db.execute("select session_id,ordinal,role,created_at,substr(raw_json,1,500) from turns where raw_json like ? order by session_id,ordinal limit ?", (pattern, options.limit))
            for row in rows:
                print("\t".join("" if value is None else str(value) for value in row))
        elif options.archive_command == "claims":
            claims_db = path.parent / "views" / "views.sqlite"
            claims = _archive_db(claims_db)
            try:
                for row in claims.execute("select claim_id,claim_type,text,metadata_json from claims order by claim_id limit ?", (options.limit,)):
                    print(json.dumps({"id": row[0], "type": row[1], "text": row[2].decode("utf-8"), "metadata": json.loads(row[3])}, ensure_ascii=False))
            finally:
                claims.close()
        elif options.archive_command == "tool-output":
            row = db.execute("select session_id,turn_id,channel,status,raw_json from tool_events where event_id=?", (options.output_id,)).fetchone()
            if row is None:
                raise SetupError(f"Tool event not found: {options.output_id}")
            print(json.dumps({"session_id": row[0], "turn_id": row[1], "channel": row[2], "status": row[3], "raw": json.loads(row[4])}, ensure_ascii=False))
    finally:
        db.close()


def _parse_env(path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if "=" not in line:
            raise SetupError("Existing .env has an invalid line; repair it without deleting your key.")
        name, value = line.split("=", 1)
        values[name] = value
    return values


def _store_exclusive(path: Path, body: str) -> None:
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL
    if hasattr(os, "O_NOFOLLOW"):
        flags |= os.O_NOFOLLOW
    fd = os.open(str(path), flags, 0o600)
    try:
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as stream:
            stream.write(body)
    except BaseException:
        path.unlink(missing_ok=True)
        raise
    if os.name == "posix":
        path.chmod(0o600)


def _compose_yaml(build_source: Path | str | None) -> str:
    build = ""
    if build_source:
        import json
        build = ("    build:\n"
                 f"      context: {json.dumps(str(build_source))}\n"
                 "      dockerfile: Dockerfile\n")
    return (
        "name: moolbase\n"
        "services:\n"
        "  moolbase:\n"
        '    image: ${MOOLBASE_IMAGE:?MOOLBASE_IMAGE must be set}\n'
        "    platform: linux/amd64\n"
        + build +
        "    environment:\n"
        '      GRAPHENEDB_API_KEY: ${GRAPHENEDB_API_KEY:?Local API key must be set}\n'
        "    ports:\n"
        '      - "127.0.0.1:${MOOLBASE_PORT:-8080}:8080"\n'
        "    volumes:\n"
        "      - moolbase-data:/var/lib/graphenedb\n"
        "    restart: unless-stopped\n"
        "    security_opt:\n"
        "      - no-new-privileges:true\n"
        "    read_only: true\n"
        "    tmpfs:\n"
        "      - /tmp\n"
        "volumes:\n"
        "  moolbase-data:\n"
    )


def _validate_home(home: Path) -> None:
    if home.is_symlink():
        raise SetupError("Refusing a symlinked installation directory.")
    if home.exists() and not home.is_dir():
        raise SetupError("Installation path exists but is not a directory.")


def _ensure_config(home: Path, image: str, port: int, build_source: Path | str | None) -> tuple[dict[str, str], bool]:
    _validate_home(home)
    env_path, compose_path = home / ".env", home / "compose.yaml"
    if env_path.is_symlink() or compose_path.is_symlink():
        raise SetupError("Refusing symlinked configuration files.")
    if env_path.exists() != compose_path.exists():
        raise SetupError("Partial configuration detected. Restore the missing file; the existing key was not overwritten.")
    if env_path.exists():
        values = _parse_env(env_path)
        if not KEY_PATTERN.fullmatch(values.get("GRAPHENEDB_API_KEY", "")):
            raise SetupError("Existing API key must be 64 hexadecimal characters; repair it manually.")
        if not IMAGE_PATTERN.fullmatch(values.get("MOOLBASE_IMAGE", "")):
            raise SetupError("Existing image reference is invalid.")
        if not values.get("MOOLBASE_PORT", "").isdigit() or not 1024 <= int(values["MOOLBASE_PORT"]) <= 65535:
            raise SetupError("Existing host port is invalid.")
        if values.get("MOOLBASE_MODE", "registry") not in ("registry", "source"):
            raise SetupError("Existing installation mode is invalid.")
        return values, False
    home.mkdir(parents=True, exist_ok=True, mode=0o700)
    if os.name == "posix":
        home.chmod(0o700)
    # No shared/default keys; generated independently for each installation.
    key = secrets.token_hex(32)
    values = {
        "GRAPHENEDB_API_KEY": key,
        "MOOLBASE_IMAGE": "moolbase:local" if isinstance(build_source, Path) else image,
        "MOOLBASE_PORT": str(port),
        "MOOLBASE_MODE": "source" if build_source else "registry",
    }
    body = "# MoolBase local instance; never share or commit this file.\n" + "".join(
        f"{name}={value}\n" for name, value in values.items()
    )
    try:
        _store_exclusive(env_path, body)
        _store_exclusive(compose_path, _compose_yaml(build_source))
    except BaseException:
        if not compose_path.exists():
            env_path.unlink(missing_ok=True)
        raise
    return values, True


def _docker(args: list[str], values: dict[str, str], home: Path) -> str:
    env = os.environ.copy()
    # OS-level env values must not override this installation's saved key.
    env.update(values)
    cmd = ["docker", "compose", "-f", str(home / "compose.yaml"),
           "--env-file", str(home / ".env")] + args
    try:
        result = subprocess.run(cmd, cwd=str(home), env=env, capture_output=True, text=True, check=False)
    except OSError as exc:
        raise SetupError("Could not run Docker; check Docker Desktop or Docker Engine.") from exc
    if result.returncode:
        raw = (result.stderr or result.stdout).strip()
        raw = raw.replace(values["GRAPHENEDB_API_KEY"], "[REDACTED]")
        raise SetupError(f"Docker command failed ({' '.join(args)}): {raw[:1600]}")
    return result.stdout


def _run_init(options: argparse.Namespace) -> None:
    home = options.dir.expanduser().absolute()
    source = options.build_source.expanduser().absolute() if options.build_source else None
    if source and not (source / "Dockerfile").is_file():
        raise SetupError("--build-source requires a MoolBase directory with Dockerfile.")
    if source and not (source / "CMakeLists.txt").is_file():
        raise SetupError("--build-source requires the MoolBase source checkout.")
    if source is None and options.image is None:
        source = PINNED_SOURCE
    if not IMAGE_PATTERN.fullmatch(options.image or DEFAULT_IMAGE):
        raise SetupError("--image requires an explicitly version-tagged Docker image.")
    if not options.no_start and not shutil.which("docker"):
        raise SetupError("Docker CLI not found. Install and start Docker Desktop or use --no-start.")
    values, created = _ensure_config(home, options.image or DEFAULT_IMAGE, options.port, source)
    print(f"{'Created' if created else 'Reusing'} private MoolBase configuration in {home} (key hidden).")
    if options.no_start:
        print("Configuration only; Docker was not started (--no-start).")
        return
    if values.get("MOOLBASE_MODE", "registry") == "source":
        command = ["up", "-d", "--build"]
        if values["MOOLBASE_IMAGE"] == DEFAULT_IMAGE:
            print("Building audit.4 and waiting for Docker health. First startup can take several minutes.", flush=True)
            command.extend(["--wait", "--wait-timeout", "120"])
        _docker(command, values, home)
    else:
        try:
            _docker(["pull", "moolbase"], values, home)
        except SetupError as exc:
            raise SetupError(str(exc) +
                "\nThe image tag may not yet be published. Retry later, or use --build-source PATH with a fresh directory.") from exc
        _docker(["up", "-d", "--no-build"], values, home)
    print(f"Container start requested. Check with: moolbase status --dir {home}")
    print(f"Local authenticated API: http://127.0.0.1:{values['MOOLBASE_PORT']} (not a web UI)")


def _run_status(options: argparse.Namespace) -> None:
    home = options.dir.expanduser().absolute()
    if not (home / ".env").is_file() or not (home / "compose.yaml").is_file():
        raise SetupError("No MoolBase configuration found. Run moolbase init first.")
    values = _parse_env(home / ".env")
    if not KEY_PATTERN.fullmatch(values.get("GRAPHENEDB_API_KEY", "")):
        raise SetupError("Existing installation key is invalid.")
    output = _docker(["ps"], values, home)
    print(output.strip() or "Docker Compose reports no containers.")
    print("Inspect the container in Docker Desktop for full health details.")


def main(argv: list[str] | None = None) -> int:
    # Redirected Windows streams otherwise default to the legacy code page.
    # Keep CLI JSON and archive text consistently readable as UTF-8.
    if sys.platform == "win32":
        for stream in (sys.stdout, sys.stderr):
            if not stream.isatty() and hasattr(stream, "reconfigure"):
                stream.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(prog="moolbase", description="Local agent memory. Start with moolbase setup.")
    sub = parser.add_subparsers(dest="command", required=True)
    version = sub.add_parser("version", help="Show the installed MoolBase package version")
    version.add_argument("--check", action="store_true", help="Ask PyPI for the latest published version")
    update = sub.add_parser("update", help="Update this installation from PyPI in place")
    update.add_argument("--check", action="store_true", help="Show the latest PyPI version without installing")
    update.add_argument("--pre", action="store_true", help="Allow pre-release versions")
    setup = sub.add_parser("setup", help="Prepare local notes and connect installed MCP clients")
    setup.add_argument("--dir", type=Path, default=DEFAULT_HOME / "local")
    setup.add_argument("--verify", action="store_true",
                       help="Test saved MCP launch settings and temporary note persistence")
    setup.add_argument("--client", action="append", choices=["codex", "cursor", "claude-desktop", "claude-code", "vscode"],
                       help="Connect only this client (repeatable). Default: all detected clients.")
    init = sub.add_parser("init", help="Create a unique local key and start the native Docker server")
    init.add_argument("--dir", type=Path, default=DEFAULT_HOME, help="Private installation directory")
    init.add_argument("--image", help="Explicit Docker image and tag")
    init.add_argument("--port", type=int, default=8080, choices=range(1024, 65536), metavar="1024..65535")
    init.add_argument("--build-source", type=Path, help="Build the native engine from a local source checkout")
    init.add_argument("--no-start", action="store_true", help="Write configuration only, without Docker")
    status = sub.add_parser("status", help="Show Docker Compose status")
    status.add_argument("--dir", type=Path, default=DEFAULT_HOME)
    memory = sub.add_parser("memory", help="Inspect and manage local memories")
    memory.add_argument("--dir", type=Path, default=DEFAULT_HOME / "local")
    memory_sub = memory.add_subparsers(dest="memory_command", required=True)
    remember = memory_sub.add_parser("remember", help="Store a note")
    remember.add_argument("text")
    remember.add_argument("--workspace", default="default")
    remember.add_argument("--collection", default="notes")
    recall = memory_sub.add_parser("recall", help="Search notes")
    recall.add_argument("query", nargs="?", default="")
    recall.add_argument("--limit", type=int, default=5)
    recall.add_argument("--workspace", default="default")
    recall.add_argument("--collection")
    recall.add_argument("--cursor")
    browse = memory_sub.add_parser("list", help="Browse stored records without a search query")
    browse.add_argument("--limit", type=int, default=10)
    browse.add_argument("--workspace", default="default")
    browse.add_argument("--collection")
    browse.add_argument("--cursor")
    get = memory_sub.add_parser("get", help="Read one note")
    get.add_argument("id", type=int)
    get.add_argument("--workspace", default="default")
    hist = memory_sub.add_parser("history", help="Read note revisions")
    hist.add_argument("id", type=int)
    hist.add_argument("--limit", type=int, default=10)
    hist.add_argument("--workspace", default="default")
    hist.add_argument("--cursor")
    catalog = sub.add_parser("catalog", help="List workspaces, collections and saved views")
    catalog.add_argument("--dir", type=Path, default=DEFAULT_HOME / "local")
    catalog.add_argument("--workspace", default="default")
    catalog.add_argument("--cursor")
    reasoning = sub.add_parser("reasoning", help="Configure and ingest into an independent native reasoning graph")
    reasoning.add_argument("--dir", type=Path, default=DEFAULT_HOME / "reasoning")
    reasoning_sub = reasoning.add_subparsers(dest="reasoning_command", required=True)
    reasoning_sub.add_parser("inspect", help="Show reasoning graph counts and encoder identity")
    reasoning_list = reasoning_sub.add_parser("list", help="Browse reasoning graph claims and witnesses")
    reasoning_list.add_argument("--limit", type=int, default=10)
    reasoning_list.add_argument("--cursor", type=int, default=0)
    configure = reasoning_sub.add_parser("configure", help="Bind a graph to the exact configured encoder")
    configure.add_argument("--adopt-existing", action="store_true", help="Assert the existing graph uses this exact encoder")
    ingest = reasoning_sub.add_parser("ingest", help="Ingest a claim with exact source quotations")
    ingest.add_argument("file", type=Path)
    reason = reasoning_sub.add_parser("query", help="Run native lattice, HypoKosh and DWM with persistent state")
    reason.add_argument("query")
    reason.add_argument("--evidence-limit", type=int, default=4)
    api = sub.add_parser("api", help="Call a documented pilot HTTP endpoint")
    api.add_argument("endpoint", help="Relative endpoint such as /v1/retrieve/bundle")
    api.add_argument("--method", choices=["GET", "POST"], default="POST")
    api.add_argument("--data", default="{}", help="JSON request body")
    api.add_argument("--dir", type=Path, default=DEFAULT_HOME)
    archive = sub.add_parser("archive", help="Read the private canonical conversation archive")
    archive.add_argument("--db", type=Path, default=Path.home() / "AppData/Local/MoolBase/canonical-history/canonical.sqlite")
    archive_sub = archive.add_subparsers(dest="archive_command", required=True)
    archive_sub.add_parser("sessions", help="List archived sessions")
    session = archive_sub.add_parser("session", help="Read one session")
    session.add_argument("session_id", type=int)
    search = archive_sub.add_parser("search", help="Search raw turn JSON")
    search.add_argument("text")
    search.add_argument("--limit", type=int, default=20)
    claims = archive_sub.add_parser("claims", help="List review-only derived claims")
    claims.add_argument("--limit", type=int, default=20)
    output = archive_sub.add_parser("tool-output", help="Read one native tool event")
    output.add_argument("output_id")
    demo = sub.add_parser("demo", help="Download verified audit.4 packages, compile and replay three examples on Linux x86_64")
    demo.add_argument("--output", type=Path, help="Save synthetic JSON receipts in a new directory")
    for name, help_text in [("doctor", "Check memory access"),
                            ("mcp", "Serve memory tools over stdio")]:
        command = sub.add_parser(name, help=help_text)
        command.add_argument("--dir", type=Path)
        command.add_argument("--backend", choices=["local", "http"])
        if name == "mcp":
            command.add_argument("--reasoning", action="store_true",
                                 help="Serve only the compact native reasoning tool from --dir")
    command.add_argument("--config", action="store_true", help="Print client JSON and exit")
    for name, help_text in [("backup", "Copy all local workspaces to an empty directory"),
                            ("validate", "Check the integrity of local workspaces"),
                            ("export", "Write one workspace to a JSON file"),
                            ("import", "Load a JSON export into a new workspace")]:
        data = sub.add_parser(name, help=help_text)
        data.add_argument("--dir", type=Path, help="Local notes directory")
        if name == "backup":
            data.add_argument("destination", type=Path)
        elif name == "validate":
            data.add_argument("--workspace", help="Default: every workspace")
        else:
            data.add_argument("file", type=Path)
            data.add_argument("--workspace", default="default")
    args = parser.parse_args(argv)
    try:
        if args.command in ("version", "update"):
            import importlib.metadata
            import urllib.request
            from packaging.version import Version
            try:
                installed = importlib.metadata.version("moolbase")
            except importlib.metadata.PackageNotFoundError:
                from . import __version__
                installed = __version__
            if args.command == "version" and not args.check:
                print(installed)
                return 0
            if args.command == "version" or args.check:
                try:
                    with urllib.request.urlopen("https://pypi.org/pypi/moolbase/json", timeout=5) as response:
                        release = json.load(response)
                    latest = release["info"]["version"]
                    if getattr(args, "pre", False):
                        latest = str(max(Version(v) for v, files in release["releases"].items()
                                         if any(not f.get("yanked", False) for f in files)))
                except (OSError, KeyError, ValueError) as exc:
                    raise SetupError(f"Cannot check PyPI: {exc}") from None
                print(json.dumps({"installed": installed, "latest": latest,
                                  "update_available": Version(latest) > Version(installed)}, indent=2))
                return 0
            command = [sys.executable, "-m", "pip", "install", "--upgrade", "moolbase"]
            if args.pre:
                command.append("--pre")
            print(f"Checking for upgrades to MoolBase {installed} using {sys.executable}", flush=True)
            launcher = Path(sys.argv[0])
            if sys.platform == "win32" and (launcher.suffix.lower() == ".exe"
                                           or launcher.with_suffix(".exe").is_file()):
                # The Windows console launcher holds moolbase.exe open until
                # this process exits. Wait for it before pip replaces the file.
                worker = """
import ctypes
from ctypes import wintypes
import subprocess
import sys

kernel = ctypes.WinDLL("kernel32", use_last_error=True)
kernel.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
kernel.OpenProcess.restype = wintypes.HANDLE
kernel.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
handle = kernel.OpenProcess(0x00100000, False, int(sys.argv[1]))
if handle:
    result = kernel.WaitForSingleObject(handle, 30000)
    kernel.CloseHandle(handle)
    if result != 0:
        sys.exit("MoolBase launcher did not exit. Retry using python -m moolbase_installer update.")
elif ctypes.get_last_error() != 87:
    sys.exit("Cannot wait for MoolBase launcher. Retry using python -m moolbase_installer update.")
result = subprocess.run(sys.argv[2:]).returncode
if result == 0:
    print("Upgrade check complete. Run moolbase setup --verify.")
else:
    print("Update failed. Check the pip error above.", file=sys.stderr)
sys.exit(result)
"""
                subprocess.Popen([sys.executable, "-I", "-c", worker, str(os.getppid()), *command])
                print("Update will finish after this launcher exits. Wait for the completion message.")
                return 0
            completed = subprocess.run(command, check=False)
            if completed.returncode:
                raise SetupError("Update failed. Try the printed pip command manually.")
            print("Upgrade check complete. Run `moolbase setup --verify` to reconnect clients.")
        elif args.command == "setup":
            from .integration import setup as configure_clients
            configure_clients(args)
        elif args.command == "demo":
            from .demo import run
            try:
                run(args.output)
            except (ValueError, subprocess.CalledProcessError) as exc:
                raise SetupError(str(exc)) from exc
        elif args.command in ("backup", "validate", "export", "import"):
            from .data import run
            run(args)
        elif args.command == "archive":
            _run_archive(args)
        elif args.command == "memory":
            from .local import LocalMemory
            home = (args.dir or DEFAULT_HOME / "local").expanduser().absolute()
            db = LocalMemory(home)
            if args.memory_command == "remember":
                result = db.remember(args.text, args.workspace, args.collection)
            elif args.memory_command == "recall":
                result = db.recall(args.query, args.limit, args.workspace, args.collection, cursor=args.cursor)
            elif args.memory_command == "list":
                result = db.recall("", args.limit, args.workspace, args.collection, cursor=args.cursor, evidence=False)
            elif args.memory_command == "get":
                result = db.get_memory(args.id, args.workspace)
            else:
                result = db.history(args.id, args.workspace, args.limit, args.cursor)
            print(json.dumps(result, ensure_ascii=False, indent=2))
        elif args.command == "catalog":
            from .local import LocalMemory
            home = (args.dir or DEFAULT_HOME / "local").expanduser().absolute()
            print(json.dumps(LocalMemory(home).catalog(args.workspace, args.cursor), ensure_ascii=False, indent=2))
        elif args.command == "reasoning":
            from .reasoning import ReasoningStore
            store = ReasoningStore(args.dir)
            if args.reasoning_command == "configure":
                result = store.configure(args.adopt_existing)
            elif args.reasoning_command == "inspect":
                result = store.inspect()
            elif args.reasoning_command == "list":
                result = store.list_records(args.limit, args.cursor)
            elif args.reasoning_command == "ingest":
                try:
                    packet = json.loads(args.file.read_text(encoding="utf-8"))
                except ValueError:
                    raise SetupError("Invalid claim JSON.") from None
                result = store.ingest_claim(packet)
            else:
                result = store.reason(args.query, args.evidence_limit)
            print(json.dumps(result, ensure_ascii=False, indent=2))
        elif args.command == "mcp" and args.reasoning:
            from .reasoning import serve
            serve((args.dir or DEFAULT_HOME / "reasoning").expanduser().absolute(), args.config)
        elif args.command == "api":
            from .memory import Memory
            try:
                payload = json.loads(args.data)
            except json.JSONDecodeError as exc:
                raise SetupError(f"Invalid JSON in --data: {exc.msg}") from None
            if not isinstance(payload, dict):
                raise SetupError("--data must be a JSON object.")
            result = Memory((args.dir or DEFAULT_HOME).expanduser().absolute()).api(
                args.endpoint, payload, args.method)
            print(json.dumps(result, ensure_ascii=False, indent=2))
        elif args.command in ("doctor", "mcp"):
            from .memory import run
            run(args)
        elif args.command == "init":
            _run_init(args)
        else:
            _run_status(args)
    except (SetupError, OSError) as exc:
        print(f"moolbase: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
