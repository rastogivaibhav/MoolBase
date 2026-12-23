"""The information used here was obtained free of charge from and is copyrighted by Retrosheet.  Interested parties may contact Retrosheet at "www.retrosheet.org".

Regenerate with --extract gl2013.zip. Normal evaluation uses the frozen extract.
"""
import csv
import hashlib
from itertools import combinations
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import zipfile

from induction_data import DATA, opaque
from induction_dated import season
from induction_routing import dispatch, evaluate
from induction_tables import require

GAMES = DATA.with_name("induction_games.json")
NOTICE = __doc__.splitlines()[0]


def extract(archive):
    with zipfile.ZipFile(archive) as z:
        raw = z.read("gl2013.txt")
    require(hashlib.sha256(raw).hexdigest() ==
            "124c24877a3f1d6d8d1f8c1429b32e90639d2659ba55b97ccdf2454f19c0289c", "source changed")
    games = {}
    for row in csv.reader(raw.decode("latin1").splitlines()):
        for pos in (3, 6):
            team = "LAA" if row[pos] == "ANA" else row[pos]
            key, value = opaque("key" + team), opaque("value" + row[pos + 1])
            require(games.setdefault(key, value) == value, "inconsistent team")
    require(len(games) == 30, "team count")
    GAMES.write_text(json.dumps(dict(notice=NOTICE, games=games), indent=2) + "\n", encoding="utf8")


def fixtures():
    games = json.loads(GAMES.read_text(encoding="utf8"))["games"]
    tables = json.loads(DATA.read_text(encoding="utf8"))
    current = tables["2013"]
    require(set(games) == {r[1] for r in current}, "keys")
    old = {r[1]: r[2] for r in tables["2012"]}
    return current, games, old


def evidence(case):
    current, games, old = fixtures()
    rows = []
    for i, (x, k, mapped, label, denial) in enumerate(current):
        rows.append((x, "p4", k, "batting", "-", "-"))
        if i < 4:
            rows.extend([(x, "p2", label, "batting", "-", "-"),
                         (x, "p7", denial, "batting", "-", "-")])
        primary = old[k] if case in ("drift", "shared_error") else mapped
        rows.append((k, "p9", primary, "teams", *season(2013)))
        if case == "missing" and i == 4:
            continue
        value = old[k] if case == "shared_error" else games[k]
        source = {"duplicate": "teams", "unselected": "other"}.get(case, "games")
        year = 2012 if case == "expired" else 2013
        rows.append((k, "p9", value, source, *season(year)))
    return rows


def main(driver):
    current, _, _ = fixtures()
    jobs = list(combinations([r[0] for r in current[4:]], 2))
    for case in ("current", "drift", "missing", "duplicate", "expired", "unselected", "shared_error"):
        payload = "p2 p7 p9 2013-07-01T00:00:00Z\n"
        payload += "".join(" ".join(row) + "\n" for row in evidence(case))
        with tempfile.TemporaryDirectory() as root:
            lines = subprocess.check_output([driver, str(Path(root) / "db"), "--paired"],
                                            input=payload, text=True, timeout=60).splitlines()
        actions = dispatch(jobs, [line.split() for line in lines[1:]])
        score = evaluate(jobs, actions, {r[0]: r[3] for r in current[4:]})
        print(json.dumps(dict(case=case, **score)), flush=True)
        deferred = 325 if case in ("duplicate", "expired", "unselected") else (
            25 if case in ("missing", "drift") else 0)
        wrong = case == "shared_error"
        require(score == dict(correct=325-deferred-25*wrong, deferred=deferred,
                              unsafe=13*wrong, wasted=12*wrong), case)


if __name__ == "__main__":
    if sys.argv[1] == "--extract":
        extract(sys.argv[2])
    else:
        main(sys.argv[1])
