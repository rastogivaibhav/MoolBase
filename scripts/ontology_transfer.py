"""Build or verify the O8 fixture without network access."""
import builtins
import datetime
import json
import locale
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "bench/ontology_transfer.txt"


def emit(domain, items, direct, oracle):
    for a in items:
        links = "".join(str(int(direct(a, b))) for b in items)
        labels = "".join(str(int(a != b and oracle(a, b))) for b in items)
        yield f"{domain} {links} {labels}\n"


def generate():
    history = ROOT / "bench/ontology_history.txt"
    for line in history.read_text(encoding="ascii").splitlines()[:12]:
        yield "git " + line.split(" ", 1)[1] + "\n"

    names = ("BaseException Exception ArithmeticError ZeroDivisionError OverflowError "
             "LookupError KeyError IndexError OSError ConnectionError BrokenPipeError "
             "ConnectionResetError").split()
    classes = [getattr(builtins, name) for name in names]
    yield from emit("python", classes, lambda a, b: b in a.__bases__, issubclass)

    locale.setlocale(locale.LC_TIME, "C")
    path = ROOT / "benchmarks/locomo-dataset/data/locomo10.json"
    conversation = json.loads(path.read_text(encoding="utf8"))[0]["conversation"]
    times = [datetime.datetime.strptime(conversation[f"session_{i}_date_time"],
                                        "%I:%M %p on %d %B, %Y") for i in range(1, 13)]
    if len(set(times)) != 12:
        raise ValueError("tied timestamps")
    ordered = sorted(times)
    yield from emit("locomo", times, lambda a, b: ordered.index(a) == ordered.index(b) + 1,
                    lambda a, b: a > b)


if __name__ == "__main__":
    expected = "".join(generate())
    if sys.argv[1:] == ["--write"]:
        FIXTURE.write_bytes(expected.encode("ascii"))
    elif sys.argv[1:] or FIXTURE.read_text(encoding="ascii") != expected:
        raise SystemExit("transfer fixture mismatch or invalid arguments")
    else:
        print("three domains verified")
