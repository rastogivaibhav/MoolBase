"""Run the three official audit.4 examples in a disposable Linux directory."""
import hashlib
import json
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
from urllib.request import urlopen
from zipfile import ZipFile

BASE = "https://moolbase.rasvai.com/downloads/"
DB = "moolbase-0.6.0-audit.4-linux-x86_64"
EXAMPLES = "moolbase-0.6.0-audit.4-examples"
PINS = {
    DB + "-db.zip": "0705185dc2c929f64b7fcbef761b96cc844b50f2a130f9aa5f20adfb051deb72",
    EXAMPLES + "-only.zip": "ae288fc2941388147468b1cceb864651e488bd3b88f9b810de3ee63c1b1b1936",
}


def download(root):
    for name, expected in PINS.items():
        with urlopen(BASE + name, timeout=60) as response:
            data = response.read(8 * 1024 * 1024)
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f"Checksum mismatch for {name}")
        (root / name).write_bytes(data)
    # Only the two byte-pinned release artifacts reach extraction.
    for name in PINS:
        with ZipFile(root / name) as archive:
            archive.extractall(root)


def display(receipt):
    states = receipt["states"]
    if len(states) < 2 or not all(s["ok"] and s["receipt"]["coreExecuted"]
                                 and s["receipt"]["noSilentPromotion"] for s in states):
        raise ValueError("Incomplete native execution")
    last = states[-1]
    if not last["bundleHash"] or any(last[k] != states[-2][k]
                                     for k in ("bundleHash", "status", "answer")):
        raise ValueError("Reopen changed the decision or evidence")
    previous = None
    for i, state in enumerate(states):
        key = (state["status"], state["answer"])
        if key == previous and i != len(states) - 1:
            continue
        previous = key
        label = "No selection"
        if state["answer"]:
            matches = [t["content"] for t in state["targets"] if t["id"] == state["answer"]]
            if len(matches) != 1:
                raise ValueError("Ambiguous decision target")
            label = matches[0]
        step = "reopened" if i == len(states) - 1 else str(i)
        print(f"  {step}: {state['status']} | {label}")


def run(output):
    if sys.platform != "linux" or platform.machine() != "x86_64":
        raise ValueError("demo requires Linux x86_64 (including WSL). See https://moolbase.rasvai.com/INSTALL")
    if not shutil.which("cmake"):
        raise ValueError("Install CMake 3.16+ and a C++20 compiler first")
    if output and output.exists():
        raise ValueError("Choose a new output directory")
    with tempfile.TemporaryDirectory(prefix="moolbase-") as temp:
        root = Path(temp)
        download(root)
        src = root / EXAMPLES
        build = root / "build"
        reports = root / "receipts"
        config = root / DB / "lib/cmake/GrapheneDB"
        subprocess.run(["cmake", "-S", str(src), "-B", str(build),
                        "-DCMAKE_BUILD_TYPE=Release", f"-DGrapheneDB_DIR={config}",
                        f"-DCMAKE_PREFIX_PATH={root / DB}"], check=True)
        subprocess.run(["cmake", "--build", str(build), "-j2"], check=True)
        subprocess.run([sys.executable, str(src / "examples/customer_showcase/run.py"),
                        "--binary", str(build / "moolbase_customer_showcase"),
                        "--output", str(reports)], cwd=src, check=True)
        for name in ("memory", "incident", "conflict"):
            print(name)
            display(json.loads((reports / f"{name}.json").read_text(encoding="utf8")))
        if output:
            shutil.copytree(reports, output)
            print(f"Receipts saved in {output}")
