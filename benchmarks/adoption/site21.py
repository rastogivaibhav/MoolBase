"""Audit live discovery or stage the same URLs in a separate static export."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from html import escape
from html.parser import HTMLParser
import json
from pathlib import Path
import re
import shutil
from urllib.parse import urlsplit
from urllib.request import urlopen
import xml.etree.ElementTree as ET

HOST = "https://moolbase.rasvai.com"
REPO = "https://github.com/rastogivaibhav/MoolBase"
NS = "http://www.sitemaps.org/schemas/sitemap/0.9"
DESCRIPTIONS = {
    "index": "MoolBase is an embedded C++20 database for agent memory. Compare conflicting evidence, correct stale records and explain how a decision changed.",
    "learn": "Learn how MoolBase groups sources and revises a decision as observations change.",
    "INSTALL": "Install MoolBase audit.4 on Linux or build from source. Verify the archives and run a local memory correction.",
    "AGENT_INTEGRATION": "Connect a local application to the MoolBase evidence engine with the native adapter or pilot HTTP server.",
    "API_EXAMPLE": "Follow one observation through the MoolBase adapter and inspect the resulting evidence receipt.",
    "CAPABILITIES": "Check which MoolBase capabilities are available in the embedded database, pilot server and Evidence Lab.",
    "VALIDATION": "Review the tests behind MoolBase and the limits of its evaluation results.",
    "RELEASE_v0.6.0-audit.4": "Read the server and storage fixes included in the audit.4 evaluation packages.",
    "RELEASE_v0.6.0-audit.3": "Reproduce the Evidence Lab with audit.3 and review known defects before selecting a version.",
    "PACKAGE_ERRATA": "Check corrections and limitations of historical MoolBase packages.",
    "explore": "Run the Evidence Lab in your browser and inspect changing answers, alternatives and supporting observations.",
    "agents": "Choose a MoolBase integration path and see what provenance and verification your application supplies.",
    "developers": "Start the local MoolBase server and send a first evidence request from your application.",
    "api": "Inspect the MoolBase pilot HTTP endpoints, request fields and response contracts.",
    "TEMPORAL_EXAMPLE": "Use validity metadata to retrieve evidence for a specific point in time.",
    "lab": "Inspect evidence and decision states in the table view of the MoolBase Evidence Lab.",
    "architecture": "Explore MoolBase storage, retrieval and reasoning boundaries and common developer questions.",
    "REAL_INCIDENT": "Replay Cloudflare’s November 2025 outage from a single published report and see why repeated claims do not count as independent sources.",
}


class Head(HTMLParser):
    def __init__(self):
        super().__init__()
        self.tags = {}

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        key = a.get("property") or a.get("name") or a.get("rel")
        if tag == "script" and a.get("type") == "application/ld+json":
            self.tags["schema"] = True
        if key:
            self.tags[key] = a.get("href", a.get("content", ""))


def pages(data):
    urls = [x.text for x in ET.fromstring(data).iter(f"{{{NS}}}loc")]
    if not urls or any(not url.startswith(HOST + "/") for url in urls):
        raise ValueError("Expected an official sitemap")
    return urls


def inspect_page(url, directory=None):
    if directory:
        name = urlsplit(url).path.strip("/") or "index"
        html = (directory / (name + ".html")).read_text(encoding="utf8")
        final, robots = url, None
    else:
        with urlopen(url, timeout=45) as r:
            html = r.read().decode()
            final, robots = r.url, r.headers.get("X-Robots-Tag")
    head = Head()
    head.feed(html.split("</head>")[0])
    return dict(url=url, final=final, canonical=head.tags.get("canonical"),
                description=head.tags.get("description"), og=head.tags.get("og:title"),
                schema=bool(head.tags.get("schema")), robots=robots or head.tags.get("robots"))


def stage(source, dest):
    urls = pages((source / "sitemap.xml").read_bytes())
    names = [Path(urlsplit(u).path).stem or "index" for u in urls]
    if "REAL_INCIDENT" not in names:
        names.append("REAL_INCIDENT")
    if set(names) != set(DESCRIPTIONS) or len(names) != len(DESCRIPTIONS):
        raise ValueError("Review sitemap changes first")
    if source.resolve() in dest.resolve().parents:
        raise ValueError("Stage outside the input tree")
    shutil.copytree(source, dest)
    root = ET.Element("urlset", xmlns=NS)
    for name in names:
        url = HOST + "/" + ("" if name == "index" else name)
        ET.SubElement(ET.SubElement(root, "url"), "loc").text = url
        file = dest / (name + ".html")
        head, body = file.read_text(encoding="utf8").split("</head>", 1)
        title = re.search(r"<title>(.*?)</title>", head).group(1)
        head = re.sub(r'<(?:meta|link)\s+(?:name="description"|rel="canonical"|property="og:(?:title|description|url)")[^>]*>', "", head)
        desc = escape(DESCRIPTIONS[name])
        head += (f'<link rel="canonical" href="{url}"><meta name="description" content="{desc}">'
                 f'<meta property="og:title" content="{title}"><meta property="og:url" content="{url}">'
                 f'<meta property="og:description" content="{desc}">')
        if name == "index":
            schema = {"@context": "https://schema.org", "@type": "SoftwareSourceCode",
                      "name": "MoolBase", "url": url, "codeRepository": REPO,
                      "programmingLanguage": "C++", "license": "https://www.apache.org/licenses/LICENSE-2.0"}
            head += '<script type="application/ld+json">' + json.dumps(schema) + '</script>'
            spot = 'Run the public replay</a>'
            if body.count(spot) != 1:
                raise ValueError("Public replay link changed")
            body = body.replace(spot, spot + ' · <a class="text-link" href="/REAL_INCIDENT">Read the incident analysis</a>')
        file.write_bytes((head + "</head>" + body).encode())
    ET.ElementTree(root).write(dest / "sitemap.xml", encoding="utf-8", xml_declaration=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--stage", nargs=2, type=Path, metavar=("DIST", "NEW_DIR"))
    args = parser.parse_args()
    if args.stage:
        source, dest = args.stage
        stage(source, dest)
        results = [inspect_page(url, dest) for url in pages((dest / "sitemap.xml").read_bytes())]
        if not all(p["canonical"] == p["url"] and p["description"] and p["og"] for p in results):
            raise ValueError("Incomplete metadata")
    else:
        with urlopen(HOST + "/sitemap.xml", timeout=30) as response:
            urls = pages(response.read())
        with ThreadPoolExecutor(4) as pool:
            results = list(pool.map(inspect_page, urls))
    print(json.dumps(results, indent=2))
