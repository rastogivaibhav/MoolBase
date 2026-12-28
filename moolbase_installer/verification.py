"""Probe the installed MCP adapter without executing arbitrary client configuration."""
import asyncio
from contextlib import asynccontextmanager
import json
import os
from pathlib import Path
import tempfile

import tomlkit

from .cli import SetupError
from .integration import server_settings, unique_object


@asynccontextmanager
async def session(settings):
    from mcp import ClientSession, StdioServerParameters
    from mcp.client.stdio import stdio_client

    params = StdioServerParameters(command=settings["command"], args=settings["args"])
    with open(os.devnull, "w") as log:
        async with stdio_client(params, errlog=log) as streams, ClientSession(*streams) as client:
            await client.initialize()
            tools = {tool.name for tool in (await client.list_tools()).tools}
            required = {"remember", "recall", "catalog", "get_memory", "revise", "history", "link", "save_view",
                        "forget", "unlink", "delete_view", "health"}
            if not required <= tools:
                raise ValueError("Missing MCP tools")
            yield client


async def probe(settings):
    async with session(settings):
        pass


async def round_trip(settings):
    note = "MoolBase temporary verification note"
    async with session(settings) as client:
        response = await client.call_tool("remember", {"text": note})
        if response.isError:
            raise ValueError("Write failed")
        saved = json.loads(response.content[0].text)
    async with session(settings) as client:
        response = await client.call_tool("recall", {"query": "verification", "limit": 1})
        if response.isError:
            raise ValueError("Read failed")
        hit = json.loads(response.content[0].text)["results"][0]
        if hit["id"] != saved["id"] or hit["content"] != note:
            raise ValueError("Note mismatch")


def run_check(operation, settings, label):
    async def bounded():
        await asyncio.wait_for(operation(settings), timeout=45)

    try:
        asyncio.run(bounded())
    except Exception as exc:
        # SDK task groups may include server output. Keep note text out of diagnostics.
        raise SetupError(f"{label} failed ({type(exc).__name__}). Check the Python installation "
                         "and run moolbase doctor --backend local.") from None


def check_persistence():
    with tempfile.TemporaryDirectory(prefix="moolbase-check-") as tmp:
        run_check(round_trip, server_settings(Path(tmp), "local"), "Temporary MCP note test")


def check_launch(path, section, expected):
    try:
        text = path.read_text(encoding="utf-8-sig")
        doc = tomlkit.parse(text) if path.suffix == ".toml" else json.loads(text, object_pairs_hook=unique_object)
        if doc[section]["moolbase"] != expected:
            raise ValueError
    except (ValueError, TypeError, KeyError, tomlkit.exceptions.TOMLKitError):
        raise SetupError("Saved settings changed. Close the client and rerun setup --verify.") from None
    run_check(probe, expected, "MCP launch")
