"""Validate a constrained agent recipe and execute the known Linux operations."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
from urllib.request import urlopen


BASE = "https://moolbase.rasvai.com/downloads/"
DB = "moolbase-0.6.0-audit.3-linux-x86_64"
EXAMPLES = "moolbase-0.6.0-audit.3-examples"
PINS = {
    DB + "-db.zip": "038a1c8d9ee4a39cdf9bc677335bcb1c8983b13449b67d9422591143a069ac49",
    EXAMPLES + "-only.zip": "1fcc54a0c7adb801986bf73e9cf5fd2c327d06d3a3102dda1467f57b4f91a431",
}
FILES = [name + ext for name in PINS for ext in ("", ".sha256")]
COMMANDS = [
    *(f"sha256sum -c {name}.sha256" for name in PINS),
    *(f"unzip {name}" for name in PINS),
    f'export MOOLBASE_PREFIX="$PWD/{DB}"',
    f"cd {EXAMPLES}",
    'cmake -S . -B build-showcase -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$MOOLBASE_PREFIX"',
    "cmake --build build-showcase -j2",
    "python3 examples/customer_showcase/python_memory.py",
    'python3 examples/customer_showcase/python_http.py --server "$MOOLBASE_PREFIX/bin/graphenedb_server"',
]


def validate(plan):
    if sorted(plan["downloads"]) != sorted(BASE + name for name in FILES):
        raise ValueError("Wrong package or missing checksum")
    if plan["commands"] != COMMANDS:
        raise ValueError("Expected the exact published Linux recipe in order")


def install(plan, output):
    validate(plan)
    output.mkdir(exist_ok=False, parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name in FILES:
            with urlopen(BASE + name, timeout=90) as response:
                data = response.read()
            if name in PINS:
                if hashlib.sha256(data).hexdigest() != PINS[name]:
                    raise ValueError("Archive digest mismatch")
            elif data.decode().split() != [PINS[name[:-7]], name[:-7]]:
                raise ValueError("Unexpected checksum file")
            (root / name).write_bytes(data)
        # Never pass generated text to the shell, even after validation.
        with (output / "build.log").open("w") as log:
            subprocess.run(["bash", "-ec", "\n".join(COMMANDS)], cwd=root,
                           stdout=log, stderr=subprocess.STDOUT, timeout=600, check=True)
        reports = root / EXAMPLES / "reports/customer-showcase"
        for name in ("python-memory.json", "python-http.json"):
            (output / name).write_bytes((reports / name).read_bytes())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("plan", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    install(json.loads(args.plan.read_text())["plan"], args.output)
