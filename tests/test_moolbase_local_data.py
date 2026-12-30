"""Erasure, compaction, pagination, backup, export and retrieval. Run against an installed wheel."""
from concurrent.futures import ThreadPoolExecutor
import contextlib
import importlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

from moolbase_installer.cli import SetupError, main
from moolbase_installer.local import LocalMemory

SECRET = "zebra-password-91827 lives in the blue cupboard"


def files_holding(root, text):
    """Database files containing text either raw or in the hex form records use."""
    needles = [text.encode(), text.encode().hex().encode()]
    return [p.name for p in Path(root).rglob("*")
            if p.is_file() and any(n in p.read_bytes() for n in needles)]


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.home = self.root / "home"
        self.db = LocalMemory(self.home)

    def ids(self, **kwargs):
        return [r["id"] for r in self.db.recall(**kwargs)["results"]]

    def cli(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = main(list(args))
        return code, out.getvalue() + err.getvalue()


class BrowseCLI(Case):
    def test_browse_pages(self):
        ids = {self.db.remember(f"record {i}", workspace="demo", collection="orders")["id"] for i in range(2)}
        args = ("memory", "--dir", str(self.home), "list", "--workspace", "demo", "--collection", "orders", "--limit", "1")
        code, output = self.cli(*args)
        self.assertEqual(code, 0, output)
        first = json.loads(output)
        code, output = self.cli(*args, "--cursor", first["next_cursor"])
        self.assertEqual(code, 0, output)
        second = json.loads(output)
        self.assertEqual({row["id"] for row in first["results"] + second["results"]}, ids)
        self.assertNotIn("next_cursor", second)


class Forget(Case):
    def test_erases_every_revision_from_disk_and_results(self):
        keep = self.db.remember("ordinary note about lanterns")["id"]
        secret = self.db.remember(SECRET, attributes={"owner": "quokka-owner-5521"})["id"]
        self.db.revise(secret, 1, text=SECRET + " second-draft-4417")
        self.db.link(secret, keep, "supports")
        self.db.link(keep, secret, "analogous")
        self.assertTrue(files_holding(self.home, SECRET))

        result = self.db.forget(secret)
        self.assertEqual(result["revisions_removed"], 2)
        for text in (SECRET, "second-draft-4417", "quokka-owner-5521"):
            self.assertEqual(files_holding(self.home, text), [], text)

        reopened = LocalMemory(self.home)
        self.assertEqual([r["id"] for r in reopened.recall()["results"]], [keep])
        self.assertEqual(reopened.recall("zebra cupboard")["results"], [])
        self.assertEqual(reopened.get_memory(keep)["relationships"], [])
        for call in (reopened.get_memory, reopened.history):
            with self.assertRaisesRegex(SetupError, "Unknown memory ID"):
                call(secret)
        self.assertEqual(reopened.forget(secret)["revisions_removed"], 0, "a retry is safe")
        with self.assertRaisesRegex(SetupError, "Unknown memory ID"):
            reopened.forget(999)
        self.assertTrue(reopened.validate()["valid"])
        again = reopened.remember(SECRET)
        self.assertFalse(again["replayed"])
        self.assertGreater(again["id"], secret, "forgotten IDs are not reused")

    def test_erases_checkpoint_files_left_by_an_interrupted_write(self):
        secret = self.db.remember(SECRET)["id"]
        notes = next(self.home.rglob("graphene.wal")).parent
        (notes / "graphene.data.tmp").write_bytes(SECRET.encode().hex().encode())
        self.db.recall()  # Opening the store sets the leftover file aside.
        self.assertTrue(list((notes / "recovery").glob("graphene.data.tmp.orphan-*")))
        self.db.forget(secret)
        self.assertEqual(files_holding(self.home, SECRET), [])

    def test_retry_finishes_after_a_failed_compaction(self):
        secret = self.db.remember(SECRET)["id"]
        with mock.patch.dict(os.environ, {"GRAPHENEDB_TEST_FAIL_CHECKPOINT_WRITE": "1"}):
            with self.assertRaisesRegex(SetupError, "may remain on disk"):
                self.db.forget(secret)
        self.assertEqual(self.db.recall("zebra")["results"], [], "hidden even before compaction")
        self.assertTrue(files_holding(self.home, SECRET), "still in the WAL")
        self.db.forget(secret)
        self.assertEqual(files_holding(self.home, SECRET), [])

    def test_only_touches_its_workspace(self):
        a = self.db.remember(SECRET)["id"]
        self.db.remember(SECRET, workspace="other")
        self.db.forget(a)
        self.assertEqual(len(self.db.recall(workspace="other")["results"]), 1)


class Compaction(Case):
    def test_wal_is_checkpointed_and_history_survives(self):
        first = self.db.remember("first note " + "x " * 1500)["id"]
        self.db.revise(first, 1, text="first note revised")
        for number in range(80):
            self.db.remember(f"filler {number} " + "word " * 600)
        health = self.db.health()
        self.assertTrue((self.home / "notes" / "graphene.data").is_file())
        self.assertGreater(health["data_bytes"], 0)
        self.assertLess(health["wal_bytes"], 256 * 1024)
        self.assertEqual(health["memories"], 81)
        self.assertEqual([r["revision"] for r in self.db.history(first)["revisions"]], [2, 1])
        self.assertEqual(health["status"], "ok")


class RememberAfterRevise(Case):
    def test_original_text_is_saved_again(self):
        old = self.db.remember("meet on Monday")["id"]
        self.db.revise(old, 1, text="meet on Friday")
        again = self.db.remember("meet on Monday")
        self.assertFalse(again["replayed"])
        self.assertNotEqual(again["id"], old)
        self.assertEqual(self.db.get_memory(again["id"])["content"], "meet on Monday")

    def test_current_text_is_deduplicated(self):
        old = self.db.remember("meet on Monday")["id"]
        self.db.revise(old, 1, text="meet on Friday")
        replay = self.db.remember("meet on Friday")
        self.assertEqual((replay["id"], replay["revision"], replay["replayed"]), (old, 2, True))
        self.db.revise(old, 2, text="meet on Monday")
        back = self.db.remember("meet on Monday")
        self.assertEqual((back["id"], back["revision"], back["replayed"]), (old, 3, True))


class LinksAndViews(Case):
    def test_unlink_removes_one_relation_and_allows_relinking(self):
        a = self.db.remember("alpha")["id"]
        b = self.db.remember("beta")["id"]
        first = self.db.link(a, b, "supports")
        self.db.link(a, b, "contradicts")
        self.assertEqual(self.db.unlink(a, b, "supports")["removed"], 1)
        self.assertEqual(self.db.unlink(a, b, "supports")["removed"], 0)
        for memory in (a, b):
            self.assertEqual([r["relation"] for r in self.db.get_memory(memory)["relationships"]], ["contradicts"])
        self.assertEqual(self.db.health()["links"], 1)
        again = self.db.link(a, b, "supports")
        self.assertFalse(again["replayed"])
        self.assertNotEqual(again["edge_id"], first["edge_id"])
        self.assertEqual(len(self.db.get_memory(a)["relationships"]), 2)
        self.assertEqual(self.ids(), [b, a], "removal markers are not memories")

    def test_delete_view_allows_new_filters(self):
        self.db.remember("one", attributes={"n": 1})
        self.db.remember("two", attributes={"n": 2})
        self.db.save_view("chosen", attributes={"n": 1})
        with self.assertRaisesRegex(SetupError, "different filters"):
            self.db.save_view("chosen", attributes={"n": 2})
        self.assertEqual(self.db.delete_view("chosen")["removed"], 1)
        self.assertEqual(self.db.delete_view("chosen")["removed"], 0)
        with self.assertRaisesRegex(SetupError, "Unknown view"):
            self.db.recall(view="chosen")
        self.db.save_view("chosen", attributes={"n": 2})
        self.assertEqual(self.db.recall(view="chosen")["results"][0]["content"], "two")
        self.assertEqual(len(self.db.catalog()["views"]), 1)


class EvidenceChains(Case):
    def test_middle_findings_and_table_survive_without_query_words(self):
        a = self.db.remember("sunflower")["id"]
        filler = "Unrelated planning notes. " * 40
        findings = "**Verified results**\n- Legacy files loaded.\n- Corrupt input was rejected."
        table = "| Mode | Time |\n|---|---|\n| Before | 98 |\n| After | 41 |"
        b = self.db.remember(f"{filler}\n{findings}\n{filler}")["id"]
        c = self.db.remember(f"{filler}\n{table}\n{filler}")["id"]
        self.db.link(a, b, "supports")
        self.db.link(b, c, "supports")
        page = json.loads(self.db.mcp_recall("sunflower"))
        self.assertLess(list(page).index("evidence"), list(page).index("results"))
        first, second = page["evidence"]
        self.assertIn(findings, first["excerpt"])
        self.assertIn(table, second["excerpt"])
        for step in (first, second):
            self.assertLessEqual(len(step["excerpt"]), 600)
        self.assertNotIn("evidence", json.loads(self.db.mcp_recall("sunflower", evidence=False)))

    def test_mid_paragraph_preserves_negation_and_limits(self):
        from moolbase_installer.local import _evidence_excerpt

        filler = "Background discussion. " * 60
        fact = "It was not verified that the backup completed."
        text = filler + fact + " " + filler
        self.assertIn(fact, _evidence_excerpt(text, "unrelated"))
        self.assertEqual(_evidence_excerpt(fact, "backup"), fact)
        self.assertLessEqual(len(_evidence_excerpt("x" * 5000, "other")), 600)

    def test_three_hops_direction_and_batch(self):
        a, b, c, d, e = [self.db.remember(t)["id"] for t in
                         ("seed", "bridge", "decision", "old " * 300 + "conclusion", "fourth")]
        self.db.link(b, a, "supports")
        self.db.link(b, c, "contradicts")
        self.db.link(d, c, "supersedes")
        self.db.link(e, d, "analogous")
        result = json.loads(self.db.mcp_recall("seed"))
        steps = result.pop("evidence")
        self.assertEqual(result, self.db.recall("seed", evidence=False))
        self.assertEqual([(s["hop"], s["id"]) for s in steps], [(1, b), (2, c), (3, d)])
        self.assertEqual((steps[0]["from_id"], steps[0]["to_id"]), (b, a))
        self.assertEqual(steps[-1]["relation"], "supersedes")
        self.assertTrue(all(s["origin"] == "hypothetical" for s in steps))
        self.assertLessEqual(len(steps[-1]["excerpt"]), 600)
        self.assertIn("conclusion", steps[-1]["excerpt"])
        batch = json.loads(self.db.mcp_recall(["seed", "absent"]))
        self.assertEqual(batch["evidence"], [steps, []])
        self.assertNotIn("evidence", self.db.recall())
        self.db.unlink(b, c, "contradicts")
        self.assertEqual(self.db.recall("seed")["evidence"], steps[:1])
        self.db.revise(b, 1, text="updated")
        self.assertNotIn("evidence", self.db.recall("seed"))

    def test_constraints_apply_to_every_hop(self):
        a = self.db.remember("start", attributes={"public": True})["id"]
        b = self.db.remember("middle", collection="other")["id"]
        c = self.db.remember("destination", attributes={"public": True})["id"]
        self.db.link(a, b, "supports")
        self.db.link(b, c, "supports")
        self.db.save_view("filtered", query="start", attributes={"public": True})
        self.assertNotIn("evidence", self.db.recall(view="filtered"))
        self.assertNotIn("evidence", self.db.recall("start", collection="notes"))
        self.db.link(c, a, "supports")
        self.assertEqual(len(self.db.recall("start")["evidence"]), 2)

    def test_fanout_and_pagination(self):
        a = self.db.remember("seed old")["id"]
        b = self.db.remember("seed new")["id"]
        for i in range(8):
            self.db.link(a, self.db.remember(f"leaf {i}")["id"], "supports")
        first = self.db.recall("seed", limit=1)
        self.assertEqual(first["results"][0]["id"], b)
        self.assertNotIn("evidence", first)
        second = self.db.recall("seed", limit=1, cursor=first["next_cursor"])
        self.assertEqual(len(second["evidence"]), 6)
        self.assertNotIn("next_cursor", second)


class Pagination(Case):
    def walk(self, call, key, **kwargs):
        seen, pages, cursor = [], 0, None
        while True:
            page = call(cursor=cursor, **kwargs)
            seen.extend(page[key])
            pages += 1
            cursor = page.get("next_cursor")
            if not cursor:
                return seen, pages

    def test_recall_pages_cover_every_match_once(self):
        made = [self.db.remember(f"lantern number {n}", attributes={"code": "AB-1"})["id"] for n in range(23)]
        for kwargs in ({}, {"query": "lantern"}, {"query": "AB-1"}):
            rows, pages = self.walk(self.db.recall, "results", limit=10, **kwargs)
            self.assertEqual(sorted(r["id"] for r in rows), made, kwargs)
            self.assertEqual(pages, 3, kwargs)
        self.assertNotIn("next_cursor", self.db.recall(limit=10, query="absentword"))

    def test_history_pages(self):
        memory = self.db.remember("v1")["id"]
        for revision in range(1, 25):
            self.db.revise(memory, revision, text=f"v{revision + 1}")
        rows, pages = self.walk(self.db.history, "revisions", id=memory, limit=20)
        self.assertEqual([r["revision"] for r in rows], list(range(25, 0, -1)))
        self.assertEqual(pages, 2)

    def test_catalog_pages(self):
        for number in range(103):
            self.db.remember("x", collection=f"c{number:03}")
        rows, pages = self.walk(self.db.catalog, "collections")
        self.assertEqual([r["collection"] for r in rows], [f"c{n:03}" for n in range(103)])
        self.assertEqual(pages, 2)

    def test_cursor_is_bound_to_its_request(self):
        for number in range(3):
            self.db.remember(f"note {number}")
        cursor = self.db.recall(limit=1)["next_cursor"]
        for kwargs in ({"query": "note", "cursor": cursor}, {"cursor": "garbage"}, {"cursor": cursor[:-4]}):
            with self.assertRaisesRegex(SetupError, "Invalid cursor"):
                self.db.recall(limit=1, **kwargs)


class BackupAndValidate(Case):
    def fill(self):
        a = self.db.remember("harbor note")["id"]
        self.db.revise(a, 1, text="harbor note updated")
        self.db.remember("inland note", workspace="inland")

    @unittest.skipUnless(os.name == "posix", "POSIX permission bits")
    def test_backup_is_private_even_in_an_existing_open_directory(self):
        self.fill()
        target = self.root / "shared"
        target.mkdir()
        target.chmod(0o755)
        self.db.backup(target)
        for path in (target, *target.rglob("*")):
            self.assertEqual(path.stat().st_mode & 0o077, 0, path)

    def test_backup_is_usable_as_a_directory(self):
        self.fill()
        target = self.root / "backup"
        code, out = self.cli("backup", "--dir", str(self.home), str(target))
        self.assertEqual(code, 0, out)
        self.db.forget(0)
        restored = LocalMemory(target)
        self.assertEqual(restored.get_memory(0)["content"], "harbor note updated")
        self.assertEqual(len(restored.history(0)["revisions"]), 2)
        self.assertEqual(restored.recall(workspace="inland")["results"][0]["content"], "inland note")
        self.assertTrue(restored.validate()["valid"])
        code, out = self.cli("backup", "--dir", str(self.home), str(target))
        self.assertEqual(code, 1)
        self.assertIn("empty backup directory", out)

    def test_validate_and_doctor_report_damage(self):
        self.fill()
        code, out = self.cli("validate", "--dir", str(self.home))
        self.assertEqual((code, out.count("ok")), (0, 2), out)
        wal = self.home / "workspaces" / "ws-inland" / "notes" / "graphene.wal"
        data = bytearray(wal.read_bytes())
        data[len(data) // 2] ^= 1
        wal.write_bytes(bytes(data))
        code, out = self.cli("validate", "--dir", str(self.home))
        self.assertEqual(code, 1, out)

    def test_doctor_reports_validation(self):
        self.fill()
        code, out = self.cli("doctor", "--backend", "local", "--dir", str(self.home))
        self.assertEqual(code, 0, out)
        self.assertIn("Validated 2 workspace(s).", out)


class ReviewRegressions(Case):
    def test_backup_of_a_directory_without_notes_fails(self):
        target = self.root / "backup"
        with self.assertRaisesRegex(SetupError, "Nothing to back up"):
            self.db.backup(target)
        self.assertFalse(target.exists())

    def test_import_rejects_repeated_and_dangling_ids(self):
        a = self.db.remember("first")["id"]
        self.db.link(self.db.remember("second")["id"], a, "supports")
        good = self.db.export_data()
        repeated = json.loads(json.dumps(good))
        repeated["memories"][1]["id"] = repeated["memories"][0]["id"]
        dangling = json.loads(json.dumps(good))
        dangling["links"][0]["to_id"] = 999
        mistyped = json.loads(json.dumps(good))
        mistyped["memories"][0]["id"] = [1]
        for document in (repeated, dangling, mistyped):
            with self.assertRaisesRegex(SetupError, "export"):
                self.db.import_data(document, "copy")
            self.assertFalse((self.home / "workspaces" / "ws-copy").exists())
        self.assertEqual(self.db.import_data(good, "copy")["memories"], 2)

    def test_export_import_keeps_working_after_a_rejection(self):
        self.db.remember("kept")
        with self.assertRaises(SetupError):
            self.db.import_data({"format": "moolbase-export-v1"}, "copy")
        self.assertEqual(self.db.import_data(self.db.export_data(), "copy")["memories"], 1)


class ExportImport(Case):
    def fill(self):
        a = self.db.remember("draft one", collection="orders", attributes={"city": "Oslo", "n": 2.5})["id"]
        b = self.db.remember("second", attributes={"ok": True})["id"]
        self.db.link(a, b, "supports")
        self.db.revise(a, 1, text="draft two \u2603\n\t=tab")
        self.db.link(b, a, "analogous")
        self.db.link(a, b, "supersedes")
        self.db.unlink(a, b, "supersedes")
        self.db.save_view("oslo", collection="orders", attributes={"city": "Oslo"})
        self.db.save_view("words", query="second")
        # Two memories with identical current content must stay two.
        c = self.db.remember("twin")["id"]
        d = self.db.remember("other")["id"]
        self.db.revise(d, 1, text="twin")
        return a, b, c, d

    @staticmethod
    def shape(document):
        number = {m["id"]: i for i, m in enumerate(document["memories"])}
        links = sorted((number[l["from_id"]], number[l["to_id"]], l["relation"],
                        l["from_revision"], l["to_revision"]) for l in document["links"])
        return ([(m["collection"], m["revisions"]) for m in document["memories"]], links, document["views"])

    def test_round_trip_into_a_new_workspace(self):
        a, *_ = self.fill()
        path = self.root / "export.json"
        code, out = self.cli("export", "--dir", str(self.home), str(path))
        self.assertEqual(code, 0, out)
        code, out = self.cli("import", "--dir", str(self.home), str(path), "--workspace", "copy")
        self.assertEqual(code, 0, out)
        original = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(self.shape(self.db.export_data("copy")), self.shape(original))
        self.assertEqual(len(original["memories"]), 4)
        links = self.db.get_memory(a, "copy")["relationships"]
        self.assertEqual({r["relation"]: r["status"] for r in links},
                         {"supports": "needs_review", "analogous": "current"})
        self.assertEqual(self.db.recall(workspace="copy", view="words")["results"][0]["content"], "second")
        code, out = self.cli("export", "--dir", str(self.home), str(path))
        self.assertEqual(code, 1, "an export never overwrites a file")

    def test_default_workspace_of_a_new_directory(self):
        self.fill()
        other = LocalMemory(self.root / "fresh")
        other.import_data(self.db.export_data())
        self.assertEqual(self.shape(other.export_data()), self.shape(self.db.export_data()))

    def test_failed_import_leaves_nothing_behind(self):
        self.fill()
        good = self.db.export_data()
        with self.assertRaisesRegex(SetupError, "does not exist yet"):
            self.db.import_data(good)
        broken = json.loads(json.dumps(good))
        broken["links"][0]["relation"] = "bogus"  # Fails after the memories are staged.
        dangling = json.loads(json.dumps(good))
        dangling["links"][0]["from_id"] = 999
        for document in (broken, dangling, {"format": "other"}, {"format": good["format"]}):
            with self.assertRaises(SetupError):
                self.db.import_data(document, "bad")
        self.assertEqual(self.db.catalog()["workspaces"], ["default"])
        self.assertEqual(list((self.home / "workspaces").iterdir()), [])


class AuditLog(Case):
    def entries(self):
        return [json.loads(line) for line in (self.home / "audit.log").read_text().splitlines()]

    def test_writes_are_logged_without_note_text(self):
        a = self.db.remember(SECRET, attributes={"owner": "quokka-owner-5521"})["id"]
        b = self.db.remember("plain")["id"]
        self.db.remember("plain")
        self.db.revise(a, 1, text=SECRET + " again")
        self.db.link(a, b, "supports")
        self.db.unlink(a, b, "supports")
        self.db.save_view("v", query="cupboard")
        self.db.delete_view("v")
        self.db.recall("cupboard")
        self.db.forget(a)
        self.assertEqual([e["tool"] for e in self.entries()],
                         ["remember", "remember", "revise", "link", "unlink",
                          "save_view", "delete_view", "forget"])
        self.assertTrue(all(e["workspace"] == "default" and e["time"] for e in self.entries()))
        self.assertEqual(self.entries()[-1]["id"], a)
        log = (self.home / "audit.log").read_text()
        for text in ("zebra", "quokka", "cupboard", "plain"):
            self.assertNotIn(text, log)

    def test_log_rotates(self):
        (self.home / "audit.log").write_text("x" * (1024 * 1024 + 1))
        self.db.remember("after rotation")
        self.assertTrue((self.home / "audit.log.1").is_file())
        self.assertEqual(len(self.entries()), 1)


EMBEDDER = '''
GROUPS = [("car", "automobile", "vehicle"), ("fruit", "banana", "apple"), ("sea", "ocean", "harbor")]

def embed(text):
    words = text.lower().split()
    return [float(sum(w in group for w in words)) for group in GROUPS] + [0.01]
'''


class SemanticRetrieval(Case):
    def setUp(self):
        super().setUp()
        (self.root / "fake_embedder.py").write_text(EMBEDDER)
        sys.path.insert(0, str(self.root))
        self.addCleanup(sys.path.remove, str(self.root))
        self.addCleanup(sys.modules.pop, "fake_embedder", None)

    def enabled(self):
        return mock.patch.dict(os.environ, {"MOOLBASE_EMBEDDER": "fake_embedder:embed"})

    def test_embedder_finds_synonyms_keywords_cannot(self):
        with self.enabled():
            car = self.db.remember("my automobile is red", workspace="sem")["id"]
            fruit = self.db.remember("banana bread", workspace="sem", attributes={"k": 1})["id"]
            self.assertEqual(self.ids(query="vehicle", workspace="sem", limit=1), [car])
            self.db.save_view("food", workspace="sem", query="apple")
            self.assertEqual(self.ids(view="food", workspace="sem", limit=1), [fruit])
            self.db.revise(fruit, 1, workspace="sem", attributes={"k": 2})
            self.assertEqual(self.ids(query="apple", workspace="sem", limit=1), [fruit])
            self.assertEqual(self.db.health("sem")["retrieval"], "embedding")
            self.assertTrue(self.db.health("sem")["valid"])

            self.db.backup(self.root / "backup")
            self.assertEqual([r["id"] for r in LocalMemory(self.root / "backup")
                              .recall("vehicle", 1, workspace="sem")["results"]], [car])
            self.db.import_data(self.db.export_data("sem"), "semcopy")
            self.assertEqual(self.db.health("semcopy")["retrieval"], "embedding")
            self.assertEqual(len(self.ids(query="vehicle", workspace="semcopy", limit=1)), 1)
        with self.assertRaisesRegex(SetupError, "MOOLBASE_EMBEDDER=fake_embedder:embed"):
            self.db.recall("vehicle", workspace="sem")
        # Calls that compute no vector work without the embedder.
        self.assertTrue(self.db.validate("sem")["valid"])
        self.assertEqual(self.db.health("sem")["memories"], 2)
        self.assertEqual(self.db.forget(car, "sem")["revisions_removed"], 1)
        self.assertEqual(len(self.db.recall(workspace="sem")["results"]), 1)

    def test_failed_first_write_leaves_no_embedding_settings(self):
        with self.enabled():
            with mock.patch.object(LocalMemory, "_run", side_effect=SetupError("engine down")):
                with self.assertRaisesRegex(SetupError, "engine down"):
                    self.db.remember("my automobile is red")
        self.assertFalse((self.home / "embedding.json").exists())
        self.db.remember("my automobile is red")
        self.assertEqual(self.db.health()["retrieval"], "keyword")

    def test_settings_left_by_an_interrupted_first_write_are_discarded(self):
        (self.home / "embedding.json").write_text('{"embedder": "gone:embed", "dimension": 8}')
        self.db.remember("plain note")
        self.assertEqual(self.db.health()["retrieval"], "keyword")

    def test_concurrent_first_writes_agree_on_the_store(self):
        with self.enabled():
            with ThreadPoolExecutor(6) as pool:
                made = list(pool.map(lambda i: self.db.remember(f"note {i}", workspace="race"), range(6)))
            self.assertEqual(sorted(r["id"] for r in made), list(range(6)))
            self.assertEqual(self.db.health("race")["retrieval"], "embedding")
            self.assertTrue(self.db.health("race")["valid"])

    def test_existing_keyword_store_keeps_keyword_retrieval(self):
        self.db.remember("my automobile is red")
        with self.enabled():
            self.assertEqual(self.ids(query="vehicle"), [])
            self.assertEqual(self.db.health()["retrieval"], "keyword")
        self.assertFalse((self.home / "embedding.json").exists())

    def test_bad_embedders_are_refused(self):
        with mock.patch.dict(os.environ, {"MOOLBASE_EMBEDDER": "no_such_module:embed"}):
            with self.assertRaisesRegex(SetupError, "Cannot load"):
                self.db.remember("x")
        (self.root / "bad_embedder.py").write_text("def embed(text):\n    return [float('nan'), 1.0]\n")
        self.addCleanup(sys.modules.pop, "bad_embedder", None)
        importlib.invalidate_caches()
        with mock.patch.dict(os.environ, {"MOOLBASE_EMBEDDER": "bad_embedder:embed"}):
            with self.assertRaisesRegex(SetupError, "finite"):
                self.db.remember("x")


class McpSurface(unittest.IsolatedAsyncioTestCase):
    async def test_new_tools_hints_and_cursors(self):
        from moolbase_installer.integration import server_settings
        from moolbase_installer.verification import session

        async def call(tool, **kwargs):
            result = await client.call_tool(tool, kwargs)
            self.assertFalse(result.isError, result)
            return json.loads(result.content[0].text)

        with tempfile.TemporaryDirectory() as tmp:
            async with session(server_settings(Path(tmp), "local")) as client:
                hints = {t.name: t.annotations for t in (await client.list_tools()).tools}
                self.assertEqual(len(hints), 12)
                for name in ("forget", "unlink", "delete_view"):
                    self.assertTrue(hints[name].destructiveHint, name)
                    self.assertFalse(hints[name].readOnlyHint, name)
                self.assertTrue(hints["health"].readOnlyHint)
                a = (await call("remember", text="one"))["id"]
                b = (await call("remember", text="two"))["id"]
                page = await call("recall", limit=1)
                rest = await call("recall", limit=1, cursor=page["next_cursor"])
                self.assertEqual([page["results"][0]["id"], rest["results"][0]["id"]], [b, a])
                self.assertNotIn("next_cursor", rest)
                await call("link", from_id=a, to_id=b, relation="supports")
                self.assertEqual((await call("unlink", from_id=a, to_id=b, relation="supports"))["removed"], 1)
                await call("save_view", name="v")
                self.assertEqual((await call("delete_view", name="v"))["removed"], 1)
                self.assertEqual((await call("forget", id=a))["revisions_removed"], 1)
                health = await call("health")
                self.assertEqual((health["status"], health["memories"]), ("ok", 1))


if __name__ == "__main__":
    unittest.main()
