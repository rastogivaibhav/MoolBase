"""Regenerate the small P2 evidence and independently recorded labels."""
import csv
import hashlib
import io
import json
from pathlib import Path
from urllib.request import urlopen

AIR = "davidmegginson/ourairports-data/0a94ee13350a96ed1572b891f7f66abe30a39b3b/"
BALL = "vincentarelbundock/Rdatasets/1dcc2bf5f955cc1224a3e1307256e1fe86b68dae/csv/Lahman/"
DATA = Path(__file__).resolve().parents[1] / "bench" / "induction_tables.json"


def rows(path, digest):
    with urlopen("https://raw.githubusercontent.com/" + path + ".csv", timeout=60) as source:
        data = source.read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(path)
    return csv.DictReader(io.StringIO(data.decode("utf-8-sig")))


def opaque(key):
    return "x" + hashlib.sha256(key.encode()).hexdigest()[:16]


def fixture(records, lookup, domain):
    keys = sorted(records, key=lambda k: (k == "HOU", k))[:30]
    if len(keys) != 30:
        raise ValueError(domain)
    labels = sorted({lookup[k] for k in keys})
    result = []
    for i, k in enumerate(keys):
        subject, gold = records[k]
        negative = next(x for x in labels if x != gold) if i < 4 else None
        result.append([opaque(domain + subject), opaque("key" + k),
                       opaque("value" + lookup[k]), opaque("value" + gold),
                       opaque("value" + negative) if negative else None])
    return result


def main():
    countries = {r["code"]: r["continent"] for r in rows(
        AIR + "countries", "2a9dbee691125b0cdb8ceb5fe227c48c903f99c488963b8e53e2ab366521c639")}
    airports = {}
    for r in rows(AIR + "airports", "483b12afa32ba9aea47615fefef0f9250dfdc8a0bd5a53cd3d8256749b0e5204"):
        k = r["iso_country"]
        if k in countries:
            item = (r["ident"], r["continent"])
            airports[k] = min(item, airports.get(k, item))
    teams = {(r["yearID"], r["teamID"]): r["lgID"] for r in rows(
        BALL + "Teams", "9d1c390df5d2a422175f6bcfb56d099cfb9c5805586ba5e3f8c895a9952423ad")}
    stints = {}
    for r in rows(BALL + "Batting", "a4083e2d4bacf411c352686fd7c0696eaa4bc8719b718db5e9c45ac90fd95b35"):
        if r["yearID"] == "2013":
            k = r["teamID"]
            item = (r["playerID"] + "-" + r["stint"], r["lgID"])
            stints[k] = min(item, stints.get(k, item))
    tables = {"air": fixture(airports, countries, "air")}
    for year in ("2013", "2012"):
        tables[year] = fixture(stints, {k: teams[year, k] for k in stints}, "ball")
    DATA.write_text(json.dumps(tables, sort_keys=True, indent=2) + "\n", encoding="utf8")


if __name__ == "__main__":
    main()
