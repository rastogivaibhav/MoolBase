"""Discover user-level MCP configurations without touching project files."""
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile

import tomlkit

from .cli import SetupError, _store_exclusive
from .local import LocalMemory


def clients():
    home = Path.home()
    claude_dir = os.environ.get("CLAUDE_CONFIG_DIR")
    claude_home = Path(claude_dir).expanduser() if claude_dir else home
    if sys.platform == "win32":
        config = Path(os.environ.get("APPDATA", home / "AppData/Roaming"))
    elif sys.platform == "darwin":
        config = home / "Library/Application Support"
    else:
        config = Path(os.environ.get("XDG_CONFIG_HOME", home / ".config"))
    return {
        "codex": (Path(os.environ.get("CODEX_HOME", home / ".codex")) / "config.toml", "mcp_servers"),
        "cursor": (home / ".cursor/mcp.json", "mcpServers"),
        "claude-desktop": (config / "Claude/claude_desktop_config.json", "mcpServers"),
        "claude-code": (claude_home / ".claude.json", "mcpServers"),
        "vscode": (config / "Code/User/mcp.json", "servers"),
    }


def server_settings(home, backend):
    # Avoid importing packages from a client project's working directory.
    flags = ["--reasoning"] if backend == "reasoning" else ["--backend", backend]
    return {"command": sys.executable, "args": [
        "-P" if sys.version_info >= (3, 11) else "-I", "-m", "moolbase_installer",
        "mcp", *flags, "--dir", str(home)]}


def unique_object(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise ValueError("duplicate keys")
    return result


def register(path, section, settings):
    if path.is_symlink() or path.parent.is_symlink():
        raise SetupError("Refusing a symlinked configuration.")
    original = path.read_bytes() if path.exists() else None
    is_toml = path.suffix == ".toml"
    try:
        text = original.decode("utf-8-sig") if original is not None else ("" if is_toml else "{}")
        doc = tomlkit.parse(text) if is_toml else json.loads(text, object_pairs_hook=unique_object)
        if section not in doc:
            doc[section] = {}
        servers = doc[section]
        if "moolbase" in servers:
            if servers["moolbase"] == settings:
                return "already configured"
            raise SetupError("Existing moolbase entry differs. Left it unchanged.")
        servers["moolbase"] = settings
        body = tomlkit.dumps(doc) if is_toml else json.dumps(doc, indent=2) + "\n"
    except (ValueError, TypeError, KeyError, tomlkit.exceptions.TOMLKitError):
        raise SetupError("Cannot safely edit this configuration. Check its syntax.") from None

    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    if original is None:
        _store_exclusive(path, body)
        return "configured"
    fd, name = tempfile.mkstemp(dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(body.encode())
        if path.read_bytes() != original:
            raise SetupError("Configuration changed during setup. Retry with the client closed.")
        os.replace(name, path)
    finally:
        Path(name).unlink(missing_ok=True)
    return "configured"


def setup(args):
    home = args.dir.expanduser().absolute()
    LocalMemory(home).recall("connectivity", 1)
    print(f"Local database ready in {home}")
    print(f'Inspect your database: moolbase catalog --dir "{home}"')
    print(f'Browse records: moolbase memory --dir "{home}" list')
    print("Agent database guide: https://moolbase.rasvai.com/AGENT_DATABASE_GUIDE")
    targets = clients()
    names = args.client or [name for name, (path, _) in targets.items()
                            if (path.exists() if name == "claude-code" else path.parent.is_dir())
                            or (name == "codex" and shutil.which("codex"))
                            or (name == "claude-code" and shutil.which("claude"))]
    if not names:
        if args.verify:
            raise SetupError("No MCP profile to verify. Open a supported client first or specify --client.")
        print("No supported client detected. Run moolbase setup again after opening your client.")
        return
    print(f"Clients sharing this database: {', '.join(names)}. Only allow access from trusted clients.", flush=True)
    if args.verify:
        from .verification import check_launch, check_persistence
        print("Testing MCP persistence in a temporary database...", flush=True)
        check_persistence()
        print("Verified temporary note across two MCP sessions. Test data removed.")
    failed = False
    connected = []
    for name in names:
        path, section = targets[name]
        settings = server_settings(home, "local")
        if name in ("vscode", "claude-code"):
            settings["type"] = "stdio"
        try:
            result = register(path, section, settings)
            if args.verify:
                check_launch(path, section, settings)
                result += " | MCP server started, all 12 local tools available"
            print(f"{name}: {result}")
            connected.append(name)
        except (OSError, SetupError) as exc:
            failed = True
            print(f"{name}: {exc}", file=sys.stderr)
    if connected:
        print("Restart configured clients in a folder you trust. Setup cannot grant or verify client permissions.")
    if "codex" in connected:
        print("Codex: check /mcp for moolbase. For manual approvals without admin setup, use a read-only shell. Approved MCP writes still work:")
        print("  codex --sandbox read-only -c mcp_servers.moolbase.default_tools_approval_mode=prompt")
        if sys.platform == "win32":
            print("  If Codex reports an incomplete local package, use the standalone Codex CLI.")
    if "claude-code" in connected:
        print("Claude Code: review folder trust, then check /mcp for moolbase. For default permissions, launch with:")
        print("  claude --permission-mode default")
    if connected:
        print("Try: Use MoolBase to remember Blue Lantern. In a new chat, ask it to recall Lantern.")
        print("Review each request and approve once only if expected. Client policy controls prompts.")
    if failed:
        raise SetupError("Some clients were skipped. Review the messages above.")
