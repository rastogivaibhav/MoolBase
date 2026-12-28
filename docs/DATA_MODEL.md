# Local memory data model

The local MCP adapter in the **0.4.1 release** exposes eight tools. PyPI 0.4.0 and the optional HTTP adapter expose only `remember` and `recall`. Existing 0.4.0 notes open in the default workspace, in the `notes` collection, at revision 1.

## Start with one note

Ask your assistant to **remember that Iris prefers pickup**. No schema or setup of a collection is required. Later, ask it to **recall Iris**. For an existing note, ask the assistant to **revise** it to preserve its identity and history. A new `remember` call with different text creates a separate memory.

## A guide for SQL users

| Familiar concept | MoolBase | How it works |
| --- | --- | --- |
| Database | Workspace | A separate graph directory, selected by name on each call. IDs are local to a workspace. |
| Table | Collection | A named group of memories. No fixed schema or separate creation step. |
| Row | Memory | A stable ID with text, attributes and a revision number. ID 0 is valid. |
| Column | Attribute | A named string, number or boolean. Filters match stored values exactly. |
| Foreign key or join table | Relationship | A directed, labeled edge between two memories in one workspace. |
| View | Saved search | A named query and filters, evaluated against current revisions each time. |
| Change log | History | Immutable revisions of one memory, newest first. A native snapshot version refers to the whole database. |

## Try the same workflow in two clients

In Codex, ask the following.

> In MoolBase workspace harbor, remember "Iris prefers pickup" in customers with city Oslo and active true. Remember "Order R43 requests pickup" in orders with code R43. Link the order as supporting the customer preference. Save a view called active_oslo for active customers in Oslo. Run it.

In Claude Code, start a new conversation connected to the same local installation.

> In MoolBase workspace harbor, run active_oslo. Inspect the matching memory and its links. Revise that memory to "Iris prefers delivery" with city Oslo and active false. Run the view again and show the history.

With an initially empty workspace, the view returns one match before the edit and zero afterward. The order still refers to the pickup revision. Its link shows `needs_review` because one endpoint changed.

## MCP tool reference

The examples use Python-style notation to show the MCP arguments. Supply the workspace on every call. Omitting it selects `default`. Workspace, collection and view names start with a lowercase letter and allow lowercase letters, digits, hyphens and underscores up to 48 characters.

| Tool | Use |
| --- | --- |
| `remember(text, workspace, collection, attributes)` | Creates missing groups. The default collection is `notes`. Replaying the original text, collection and attributes returns the same ID. It never rolls back later revisions. |
| `recall(query, limit, workspace, collection, attributes, view)` | Searches current text by keywords. Omit the query to browse recent memories. Omit the collection to search the entire workspace. All supplied attributes must match. Use a view instead of other filters. Defaults to 5. Requests above 10 are capped at 10 and report the applied limit in the response. |
| `catalog(workspace)` | Lists workspaces, collection sizes and view definitions. Check `truncated` for lists larger than 100 entries. |
| `get_memory(id, workspace)` | Reads the current memory and up to 50 incoming and outgoing links. Check `more_links`. |
| `revise(id, expected_revision, workspace, text, attributes)` | Use the revision returned by a read. Omitted fields stay unchanged. Supplied attributes replace the entire map. Use `{}` to clear them. A conflicting edit requires a fresh read. |
| `history(id, workspace, limit)` | Returns the latest 10 revisions by default, up to 20. Check `more` for earlier entries. |
| `link(from_id, to_id, relation, workspace)` | Use `supports`, `contradicts`, `supersedes` or `analogous`. Links are hypothetical. Repeating the same link reuses its original edge and revisions. Links never change note visibility. |
| `save_view(name, workspace, query, collection, attributes)` | Saves filters in an existing workspace. Use `recall(workspace="harbor", view="active_oslo")` to run it. Use a new name for different filters. |

Each note accepts up to 4096 UTF-8 bytes. Queries accept 1024 bytes. Use up to 32 attributes with at most 4096 bytes of encoded values combined. Attribute keys start with a letter and allow letters, digits, hyphens and underscores up to 48 characters. Boolean true and the string "true" are different filters.

## How records persist

The [local adapter](../tools/moolbase_local.cpp) uses the existing [embedded API](../include/graphene/db.hpp) and [storage format](STORAGE_FORMAT.md). It opens and closes the selected database on each call. Each write uses a native node or edge write. Multiple tool calls are separate operations.

- A memory starts as a node. Its ID stays the public memory ID. Each correction appends a node with the original ID in `revision_of`. The adapter checks the expected revision while holding the database open. Internal node IDs can have gaps between public memory IDs.
- Nodes contain the original text, a 256-component keyword vector and metadata. The initial text fingerprint narrows duplicate candidates. Full text, collection and attributes determine identity. Search scores indicate keyword similarity, not factual accuracy.
- Attributes use `attr.` metadata keys and JSON scalar values. View nodes store search definitions and never appear as memories. Relationship edges record endpoint revisions. A current link still represents an unverified claim.
- The default location is `~/.moolbase/local/notes`. The named workspace `harbor` uses `~/.moolbase/local/workspaces/ws-harbor/notes`. The `--dir` option replaces the common parent. A memory reference needs both the workspace and ID.
- Recent writes can be in `graphene.wal` before a checkpoint creates `graphene.data`. Keep the entire directory together. Close all clients before copying. Use 0.4.1 or later on the destination to read both legacy Windows CRLF and LF manifests. Avoid opening a structured workspace with the older two-tool adapter because it does not understand revisions and views.

Workspaces organize records. They do not enforce access control. A client connected to the same installation can select any workspace. For separate trust boundaries use separate installations with OS permissions. Anyone with access to the files may be able to read the stored text. Clients may send retrieved text to their model provider. Keep credentials and secrets out of notes.
