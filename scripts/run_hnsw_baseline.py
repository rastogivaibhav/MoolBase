"""Phase 3B. Use a fresh directory for each dataset and build."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import time

import numpy as np

from run_faiss_baseline import summarize
from run_qdrant_baseline import local_qdrant


def prepare(exe, root, n, glove):
    if not glove:
        subprocess.run([exe, "sweep", "generate", root / "data", "384", str(n), "-"], check=True)
        return
    import h5py
    with glove.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    if digest != (
            "544af1d5e84e112cd4749571dcfd8ca109818a572f850af75a3a09e093a953c4"):
        raise ValueError("unexpected GloVe dataset")
    with h5py.File(glove) as f:
        data = np.concatenate([f["train"][:n + 100], f["test"][:1005]]).astype(np.float64)
    lengths = np.linalg.norm(data, axis=1)
    if not np.all(np.isfinite(lengths) & (lengths > 0)):
        raise ValueError("invalid embedding")
    (data / lengths[:, None]).astype(np.float32).tofile(root / "data")


def qdrant(server, root, n, d):
    data = np.memmap(root / "data", dtype=np.float32, mode="r", shape=(n + 1105, d))
    with tempfile.TemporaryDirectory(dir=root) as tmp, local_qdrant(server, Path(tmp)) as service, (
            root / "qdrant").open("w") as out:
        call, path, proc, info = service

        def log(*values):
            print(*values, file=out, flush=True)

        def peak():
            status = Path(f"/proc/{proc.pid}/status").read_text()
            return int(status.split("VmHWM:")[1].split()[0])

        def points(i):
            return [dict(id=j, vector=data[j].tolist()) for j in range(i, i + 100)]

        def ready():
            deadline = time.monotonic() + 3600
            while True:
                try:
                    state = call("GET", path)[0]["result"]
                except ConnectionError:
                    # Only retry a disconnected readiness poll, never a write.
                    time.sleep(.25)
                    state = call("GET", path)[0]["result"]
                if state["status"] == "green" and state["indexed_vectors_count"] >= n:
                    return state
                if time.monotonic() > deadline or state["status"] == "red":
                    raise RuntimeError(state)
                time.sleep(.25)

        def validate():
            count = call("POST", path + "/points/count", b'{"exact":true}')[0]
            if count["result"]["count"] != n:
                raise ValueError("wrong live count")

        def query(vector, ef):
            payload = dict(query=vector.tolist(), limit=10, params=dict(exact=False, hnsw_ef=ef),
                           with_payload=False, with_vector=False)
            response, elapsed = call("POST", path + "/points/query", json.dumps(payload))
            ids = [p["id"] for p in response["result"]["points"]]
            if len(ids) != 10 or len(set(ids)) != 10:
                raise ValueError("invalid result")
            return round(response["time"] * 1e9), elapsed, ids

        log("version", info["version"])
        call("PUT", path, json.dumps(dict(vectors=dict(size=d, distance="Cosine"), shard_number=1,
             hnsw_config=dict(m=32, ef_construct=128, full_scan_threshold=10, max_indexing_threads=4),
             optimizers_config=dict(default_segment_number=1, indexing_threshold=0))))
        start = time.monotonic_ns()
        for i in range(0, n, 100):
            call("PUT", path + "/points?wait=true", json.dumps(dict(points=points(i))))
        log("load", time.monotonic_ns() - start)
        validate()
        start = time.monotonic_ns()
        call("PATCH", path, b'{"optimizers_config":{"indexing_threshold":10}}')
        state = ready()
        log("build", time.monotonic_ns() - start, peak(), state["indexed_vectors_count"])
        cfg = state["config"]["hnsw_config"]
        if (cfg["m"], cfg["ef_construct"], cfg["full_scan_threshold"]) != (32, 128, 10):
            raise ValueError(cfg)
        for ef in [192, 64, 512, 1024, 2048, 4096, 8192, 16384]:
            count = 10 if n == 1000 else (1000 if ef == 192 else 200)
            for i in range(-5, count):
                ns, http, ids = query(data[n + 105 + i], ef)
                if i >= 0:
                    log("query", ef, ns, *ids)
                    log("http", ef, http, *ids)
            if n == 1000:
                break
        body = json.dumps(dict(operations=[dict(delete=dict(points=list(range(100)))),
                                          dict(upsert=dict(points=points(n)))]))
        start = time.monotonic_ns()
        call("POST", path + "/points/batch?wait=true", body)
        ack = time.monotonic_ns()
        ns, http, ids = query(data[n], 192)
        log("update", ack - start)
        log("refresh", ns, peak(), ids[0])
        log("first_http", http)
        state = ready()
        log("green", time.monotonic_ns() - ack, state["indexed_vectors_count"])
        validate()
        hits = [query(v, 192)[2] for v in data[n:n + 100]]
        if any(min(row) < 100 for row in hits):
            raise ValueError("stale ID")
        log("found", sum(row[0] == n + i for i, row in enumerate(hits)))


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def report(root, n, d, exe, server):
    truth = [list(map(int, line.split())) for line in (root / "truth").read_text().splitlines()]
    queries = 10 if n == 1000 else 1000
    if len(truth) != queries or any(len(t) != 10 or len(set(t)) != 10 or
                                    min(t) < 0 or max(t) >= n for t in truth):
        raise ValueError("invalid reference")
    output = dict(records=n, dimension=d, m=32, ef_construction=128,
                  corpus_sha256=digest(root / "data"), driver_sha256=digest(exe),
                  server_sha256=digest(server))
    for engine in ("flat", "hnsw", "qdrant"):
        groups, phases = {}, {}
        updated = []
        for line in (root / engine).read_text().splitlines():
            key, *fields = line.split()
            if key == "version":
                output["qdrant_version"] = fields[0]
                continue
            values = list(map(int, fields))
            if key == "after":
                if len(values) != 10 or len(set(values)) != 10 or min(values) < 100 or max(values) >= n + 100:
                    raise ValueError("invalid updated result")
                updated.append(set(values))
            elif key in ("query", "http"):
                ef, ns, *ids = values
                if len(ids) != 10 or len(set(ids)) != 10 or min(ids) < 0 or max(ids) >= n:
                    raise ValueError("invalid IDs")
                groups.setdefault((key, ef), []).append([ns, *ids])
            else:
                phases[key] = values
        effort = [192] if engine == "flat" or n == 1000 else [64, 192, 512, 1024, 2048, 4096, 8192, 16384]
        modes = ["query", "http"] if engine == "qdrant" else ["query"]
        metrics = dict(load_ms=phases["load"][0] / 1e6, build_ms=phases["build"][0] / 1e6,
                       build_peak_kib=phases["build"][1], update_ms=phases["update"][0] / 1e6,
                       first_after_ms=phases["refresh"][0] / 1e6, refresh_peak_kib=phases["refresh"][1],
                       first_id=phases["refresh"][2], replacements_top1=phases["found"][0])
        if "profile" in phases:
            keys = ("one_unfiltered", "one_filtered", "four_unfiltered", "four_filtered")
            metrics["retired_graph_p50_ms"] = dict(zip(keys, (ns / 1e6 for ns in phases["profile"]), strict=True))
        if "trace" in phases:
            lock, graph, merge, rows = phases["trace"]
            metrics.update(lock_ms=lock / 1e6, graph_ms=graph / 1e6, buffer_merge_ms=merge / 1e6,
                           buffered_rows=rows)
        if engine == "flat":
            updated_truth = updated
        if engine != "qdrant":
            if len(updated) != queries:
                raise ValueError("missing updated probes")
            metrics["updated_recall_at_10"] = sum(len(a & b) for a, b in zip(updated, updated_truth)) / (10 * queries)
            if "published" in phases:
                metrics["commit_start_to_publication_ms"] = phases["published"][0] / 1e6
            if "append" in phases:
                metrics.update(append_ms=phases["append"][0] / 1e6, lookup_ms=phases["lookup"][0] / 1e6)
        if engine == "qdrant":
            metrics.update(initial_indexed=phases["build"][2], final_indexed=phases["green"][1],
                           green_ms=phases["green"][0] / 1e6, first_http_ms=phases["first_http"][0] / 1e6)
        for mode in modes:
            metrics[mode] = {}
            for ef in effort:
                rows = groups[mode, ef]
                count = queries if ef == 192 else 200
                stats = summarize(rows, phases["build"][1], [[0, *t] for t in truth[:count]])
                del stats["peak_kib"]
                if engine == "flat" and stats["recall_at_10"] != 1:
                    raise ValueError("exact search disagrees with reference")
                metrics[mode]["exact" if engine == "flat" else ef] = dict(count=count, **stats)
        output[engine] = metrics
    (root / "results.json").write_text(json.dumps(output, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("directory", type=Path)
    parser.add_argument("server", type=Path)
    parser.add_argument("--glove", type=Path, help="ANN-Benchmarks glove-100-angular.hdf5")
    parser.add_argument("--smoke", action="store_true")
    args = parser.parse_args()
    root, server, exe = args.directory.resolve(), args.server.resolve(), args.binary.resolve()
    root.mkdir(parents=True)
    n, d = (1000 if args.smoke else 100000), (100 if args.glove else 384)
    prepare(exe, root, n, args.glove)
    for name in ("truth", "flat", "hnsw"):
        print(name, flush=True)
        with tempfile.TemporaryDirectory(dir=root) as tmp, (root / name).open("w") as out:
            subprocess.run([exe, "sweep", name, root / "data", str(d), str(n), Path(tmp) / "db"],
                           stdout=out, check=True)
    print("qdrant", flush=True)
    qdrant(server, root, n, d)
    report(root, n, d, exe, server)
    print(root / "results.json")


if __name__ == "__main__":
    main()
