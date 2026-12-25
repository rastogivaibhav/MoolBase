#!/usr/bin/env python3
"""Run existing native contracts from a clean checkout; preserve evidence."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

ROOT = Path(__file__).resolve().parents[2]
# Last reviewed source and API contract. Never infer this from the checkout.
BASE = "f41a01f7ada7059ff5e7703bf80492ea9a64879f"
EGPM = {"egpm_graph_smoke", "egpm_staged_smoke", "egpm_candidate_smoke",
        "egpm_candidate_smoke08", "egpm_qualification"}
COGNITIVE = {"graphenedb_background_cognition_tests", "graphenedb_cognitive_sharing_tests",
             "graphenedb_scoped_deduction_tests",
             "graphenedb_registry_tests",
             "graphenedb_semantic_tests",
             "graphenedb_discovery_tests",
             "graphenedb_challenge_tests",
             "graphenedb_idle_ontology_tests",
             "graphenedb_history_tests",
             "graphenedb_transfer_tests",
             "graphenedb_memory_ontology_tests",
             "graphenedb_paths_tests",
             "graphenedb_alignment_tests",
             "graphenedb_probe_tests",
             "graphenedb_adaptive_tests",
             "graphenedb_measurements_tests",
             "graphenedb_audit_measurements_tests",
             "graphenedb_induction_tests",
             "graphenedb_idle_induction_tests",
             "graphenedb_table_tests",
             "graphenedb_comparison_tests",
             "graphenedb_routing_tests",
             "graphenedb_scale_tests",
             "graphenedb_dated_tests",
             "graphenedb_reuse_tests",
             "graphenedb_corroboration_tests",
             "graphenedb_mixed_tests"}
COMMON = {"graphenedb_ontology_tests", "graphenedb_physical_lattice_primary_tests",
          "graphenedb_cognition_boundary_tests",
          "graphenedb_checkpoint_overlap_tests", "graphenedb_reopen_contract_tests",
          "graphenedb_server_critical_regression_tests",
          "graphenedb_server_hypokosh_runtime_contract_tests", "graphenedb_openapi_surface_tests"}

def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()

def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("--profile", choices=("default", "cognition", "egpm"), default="default")
    a = p.parse_args()
    if not 1 <= a.jobs <= 16:
        p.error("jobs must be 1..16")
    out = a.out.resolve()
    if out == ROOT or ROOT in out.parents:
        p.error("output must be outside source tree")
    if git("status", "--porcelain", "--untracked-files=normal"):
        p.error("use a clean checkout")
    if subprocess.run(["git", "merge-base", "--is-ancestor", BASE, "HEAD"], cwd=ROOT).returncode:
        p.error("source baseline is not an ancestor; use full clone")
    changed = git("diff", "--no-renames", "--name-only", BASE, "HEAD").splitlines()
    allowed = lambda name: name.startswith("evaluation/transfer/") or name == ".github/workflows/transfer-acceptance.yml"
    if not all(allowed(name) for name in changed):
        p.error("core or other source changes detected; review and explicitly re-pin first")
    out.mkdir(parents=True, exist_ok=False)
    tmp = out / "tmp"
    tmp.mkdir()
    enabled = a.profile == "cognition"
    egpm = a.profile == "egpm"
    build = out / "build"
    install = out / "install"
    consumer = out / "consumer"
    summary = {"source_commit": git("rev-parse", "HEAD"), "baseline": BASE, "profile": a.profile,
               "scope": "engineering acceptance only; not scientific benchmark", "steps": []}
    def save():
        (out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    def run(name, args, requires=True):
        record = {"name": name, "command": [str(x) for x in args]}
        summary["steps"].append(record)
        if not requires:
            record["status"] = "SKIP"
            save()
            return False
        start = time.monotonic()
        try:
            with (out / (name + ".log")).open("w") as log:
                result = subprocess.run(record["command"], cwd=ROOT, stdout=log,
                                        stderr=subprocess.STDOUT, timeout=3600,
                                        env={**os.environ, "PYTHONUNBUFFERED": "1", "TMPDIR": str(tmp)})
            record["exit_code"] = result.returncode
            record["status"] = "PASS" if result.returncode == 0 else "FAIL"
        except (OSError, subprocess.TimeoutExpired) as e:
            record.update(status="FAIL", error=str(e))
        record["seconds"] = time.monotonic() - start
        save()
        print(name, record["status"], flush=True)
        return record["status"] == "PASS"
    run("compiler", ["c++", "--version"])
    run("cmake-version", ["cmake", "--version"])
    run("python-version", ["python3", "--version"])
    run("platform", ["uname", "-a"])
    run("scorer-self-test", ["python3", ROOT / "evaluation/transfer/score.py", "--self-test"])
    configured = run("configure", ["cmake", "-S", ROOT, "-B", build,
        "-DGRAPHENEDB_ENABLE_COGNITION=" + ("ON" if enabled else "OFF"),
        "-DGRAPHENEDB_BUILD_EGPM=" + ("ON" if egpm else "OFF"),
        "-DCMAKE_BUILD_TYPE=Release", "-DGRAPHENEDB_BUILD_TESTS=ON",
        "-DGRAPHENEDB_BUILD_SERVER=ON", "-DGRAPHENEDB_BUILD_EXAMPLES=ON",
        "-DGRAPHENEDB_BUILD_BENCH=OFF"])
    built = run("build", ["cmake", "--build", build, "-j", a.jobs], configured)
    if run("inventory", ["ctest", "--test-dir", build, "--show-only=json-v1"], built):
        cases = json.loads((out / "inventory.log").read_text())["tests"]
        names = {case["name"] for case in cases}
        selected = (COGNITIVE if enabled else set()) | (EGPM if egpm else set())
        missing = (COMMON | selected) - names
        unexpected = ((COGNITIVE | EGPM) - selected) & names
        summary["test_count"] = len(names)
        if missing or unexpected:
            summary["steps"][-1].update(status="FAIL", missing=sorted(missing),
                                        unexpected=sorted(unexpected))
    run("ctest", ["ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error", "-j", a.jobs], built)
    binary = build / "moolbase_customer_showcase"
    server = build / "graphenedb_server"
    run("native-lifecycle", ["python3", ROOT / "examples/customer_showcase/verify.py", binary], built)
    run("native-invalid", ["python3", ROOT / "examples/customer_showcase/verify_cli.py", binary], built)
    run("http-restart", ["python3", ROOT / "examples/customer_showcase/python_http.py",
        "--server", server, "--output", out / "http-receipts.json"], built)
    run("http-contract", ["python3", ROOT / "scripts/server_pilot_contract_test.py", server], built)
    installed = run("install", ["cmake", "--install", build, "--prefix", install], built)
    consumer_config = run("consumer-configure", ["cmake", "-S", ROOT / "tests/package_consumer",
        "-B", consumer, "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_PREFIX_PATH=" + str(install)], installed)
    consumer_built = run("consumer-build", ["cmake", "--build", consumer, "-j", a.jobs], consumer_config)
    executable = consumer / "graphenedb_package_consumer"
    if run("consumer-run", [executable], consumer_built):
        log = (out / "consumer-run.log").read_text()
        if ("graphenedb_cognitive_package_consumer_passed=true" in log) != enabled:
            summary["steps"][-1].update(status="FAIL", error="installed cognition profile mismatch")
    binaries = [binary, server, executable]
    if egpm:
        binaries.extend([build / "egpm_dense_native", build / "egpm_graph_native"])
    summary["binaries"] = {str(f.relative_to(out)): digest(f) for f in binaries if f.is_file()}
    summary["accepted"] = all(s["status"] == "PASS" for s in summary["steps"])
    save()
    # Evidence manifest includes logs and receipts; excludes build/install trees.
    files = sorted(f for f in out.iterdir() if f.is_file() and f.name != "SHA256SUMS")
    (out / "SHA256SUMS").write_text("".join(f"{digest(f)}  {f.name}\n" for f in files))
    return 0 if summary["accepted"] else 1

if __name__ == "__main__":
    raise SystemExit(main())
