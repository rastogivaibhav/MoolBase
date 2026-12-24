"""Public metadata only. Never install packages based on a name match."""
import argparse
import json
from urllib.error import HTTPError, URLError
from urllib.parse import urlencode
from urllib.request import Request, urlopen

QUERIES = ["embedded agent memory", "evidence provenance database",
           "agent memory correction", "embedded database competing hypotheses"]


def get(url):
    req = Request(url, headers={"User-Agent": "database-discovery-audit/1"})
    try:
        with urlopen(req, timeout=25) as response:
            return 200, json.load(response)
    except HTTPError as exc:
        return exc.code, {}
    except (URLError, TimeoutError, ValueError):
        return None, {}


def scan():
    for q in QUERIES + ["moolbase"]:
        url = "https://api.github.com/search/repositories?" + urlencode(dict(q=q, per_page=10))
        status, data = get(url)
        yield dict(url=url, status=status, total=data.get("total_count"),
                   results=[item["full_name"] for item in data.get("items", [])])
    for url in ["https://pypi.org/pypi/moolbase/json", "https://registry.npmjs.org/moolbase",
                "https://crates.io/api/v1/crates/moolbase"]:
        status, data = get(url)
        info = data.get("info") or data.get("crate") or data
        yield dict(url=url, status=status, project=info.get("repository") or info.get("project_urls"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=argparse.FileType("x", encoding="utf8"))
    args = parser.parse_args()
    with args.output as out:
        json.dump(list(scan()), out, indent=2)
        out.write("\n")
