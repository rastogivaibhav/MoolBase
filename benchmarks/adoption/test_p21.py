import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from report21 import tally
from site21 import DESCRIPTIONS, HOST, NS, inspect_page, pages, stage


class DiscoveryTests(unittest.TestCase):
    def test_stage(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            dest = folder / "preview"
            src = folder / "dist"
            src.mkdir()
            entries = []
            for name in DESCRIPTIONS:
                url = HOST + "/" + ("" if name == "index" else name + ".html")
                if name != "REAL_INCIDENT":
                    entries.append(f"<url><loc>{url}</loc></url>")
                (src / (name + ".html")).write_text(
                    f'<head><title>{name}</title><link rel="canonical" href="{url}"></head>'
                    '<a href="explore.html">Run the public replay</a>', encoding="utf8")
            (src / "sitemap.xml").write_text(
                f'<urlset xmlns="{NS}">{"".join(entries)}</urlset>', encoding="utf8")
            stage(src, dest)
            urls = pages((dest / "sitemap.xml").read_bytes())
            self.assertIn(HOST + "/REAL_INCIDENT", urls)
            for url in urls:
                meta = inspect_page(url, dest)
                self.assertEqual(meta["canonical"], url)
                self.assertTrue(meta["description"] and meta["og"])
            self.assertTrue(inspect_page(HOST + "/", dest)["schema"])
            self.assertNotIn("REAL_INCIDENT", (src / "index.html").read_text())

    def test_missing_trial(self):
        with self.assertRaises(ValueError):
            tally([], "codex", "frozen")

    def test_reject_other_origins(self):
        with self.assertRaises(ValueError):
            pages(f'<urlset xmlns="{NS}"><url><loc>https://example.com/</loc></url></urlset>')
