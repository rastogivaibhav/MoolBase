"""Linux exact cosine comparison against a disposable local Qdrant server."""

from contextlib import contextmanager
import argparse
import http.client
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile
import time

from run_faiss_baseline import measure, run_pairs, summarize


@contextmanager
def local_qdrant(server, work):
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    key = secrets.token_hex(24)
    config = work / "config.yaml"
    config.write_text(f"""service:
  host: 127.0.0.1
  http_port: {port}
  grpc_port: null
  max_workers: 1
  api_key: {key}
storage:
  performance:
    max_search_threads: 1
""")
    conn = http.client.HTTPConnection("127.0.0.1", port, timeout=90)
    path = "/collections/phase3"

    def call(method, route, body=None):
        start = time.perf_counter_ns()
        conn.request(method, route, body, {"Content-Type": "application/json", "api-key": key})
        response = conn.getresponse()
        payload = response.read()
        elapsed = time.perf_counter_ns() - start
        if response.status != 200:
            raise RuntimeError((response.status, payload[:300]))
        return json.loads(payload), elapsed

    with (work / "log").open("w") as log:
        proc = subprocess.Popen([server, "--config-path", config, "--disable-telemetry"],
                                cwd=work, stdout=log, stderr=subprocess.STDOUT,
                                env={"PATH": os.environ["PATH"]})
    try:
        for _ in range(300):
            if proc.poll() is not None:
                raise RuntimeError((work / "log").read_text()[-1000:])
            try:
                info, _ = call("GET", "/")
                break
            except ConnectionRefusedError:
                conn.close()
                time.sleep(.1)
        else:
            raise TimeoutError("server startup")
        yield call, path, proc, info
    finally:
        conn.close()
        if proc.poll() is None:
            proc.terminate()
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def compare(exe, server, spec, work, truth):
    corpus = work / "vectors"
    with corpus.open("wb") as output:
        subprocess.run([exe, "export", str(spec["count"]), str(spec["queries"]),
                        str(spec["offset"]), "-"], stdout=output, check=True)
    with local_qdrant(server, work) as (call, path, proc, info):
        call("PUT", path, json.dumps(dict(vectors=dict(size=384, distance="Cosine"),
             shard_number=1, hnsw_config=dict(m=0),
             optimizers_config=dict(default_segment_number=1, indexing_threshold=0))))
        client, internal = [], []
        with corpus.open("rb") as vectors:
            for i in range(0, spec["count"], 100):
                points = [b'{"id":%d,"vector":%s}' % (i + j, next(vectors)) for j in range(100)]
                call("PUT", path + "/points?wait=true", b'{"points":[' + b",".join(points) + b"]}")
            count, _ = call("POST", path + "/points/count", b'{"exact":true}')
            if count["result"]["count"] != spec["count"]:
                raise ValueError("incomplete load")
            for i in range(-5, spec["queries"]):
                body = (b'{"query":' + next(vectors) + b',"limit":10,"params":{"exact":true},'
                        b'"with_payload":false,"with_vector":false}')
                result, elapsed = call("POST", path + "/points/query", body)
                ids = [p["id"] for p in result["result"]["points"]]
                if len(ids) != 10 or len(set(ids)) != 10 or min(ids) < 0 or max(ids) >= spec["count"]:
                    raise ValueError("invalid Qdrant neighbors")
                if i >= 0:
                    client.append([elapsed, *ids])
                    internal.append([result["time"] * 1e9, *ids])
        status = Path(f"/proc/{proc.pid}/status").read_text()
        peak = int(status.split("VmHWM:")[1].split()[0])
        return info["version"], summarize(internal, peak, truth), summarize(client, peak, truth)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("directory", type=Path)
    parser.add_argument("qdrant", type=Path)
    parser.add_argument("--smoke", action="store_true")
    parser.add_argument("--adapter", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    exe, root, server = args.binary.resolve(), args.directory.resolve(), args.qdrant.resolve()
    if not args.adapter:
        run_pairs(exe, root, args.smoke, "qdrant", Path(__file__).resolve(), [server])
        return
    request = json.load(sys.stdin)
    spec = request["input"]
    cpu = min(os.sched_getaffinity(0))
    os.sched_setaffinity(0, {cpu})
    truth, _ = measure(exe, "reference", spec, root)
    pair = {}
    for engine in spec["order"]:
        print(request["id"], engine, file=sys.stderr, flush=True)
        if engine == "moolbase":
            rows, peak = measure(exe, engine, spec, root)
            pair[engine] = summarize(rows, peak, truth)
        else:
            with tempfile.TemporaryDirectory(dir=root) as work:
                version, pair[engine], pair["qdrant_http"] = compare(exe, server, spec, Path(work), truth)
    receipt = dict(provider="local", requested_model="exact-cosine", model="exact-cosine",
                   qdrant_version=version, cpu=cpu, **spec)
    print(json.dumps(dict(id=request["id"], system=request["system"], status="ok",
                          result=pair, receipt=receipt)))


if __name__ == "__main__":
    main()
