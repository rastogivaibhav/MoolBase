#!/usr/bin/env python3
"""Regressions: cross-request status, JSON fidelity, evidence labels, scans, slow clients."""

from __future__ import annotations

import json
import os
import pathlib
import resource
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import traceback

BINARY = pathlib.Path(sys.argv[1]).resolve()
KEY = "critical-regression-key"
MISSING_ENDPOINT = {"error": "edge endpoints must exist and be visible"}


class Server:
    def __init__(self, directory: str, *options: str, nofile: int | None = None):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            self.port = probe.getsockname()[1]
        limit = None
        if nofile is not None:
            limit = lambda: resource.setrlimit(resource.RLIMIT_NOFILE, (nofile, nofile))
        self.process = subprocess.Popen(
            [str(BINARY), directory, "8", str(self.port), "--rate-limit-rps", "0", *options],
            env=dict(os.environ, GRAPHENEDB_API_KEY=KEY),
            stderr=subprocess.DEVNULL, preexec_fn=limit)
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise RuntimeError(f"server exited early: {self.process.returncode}")
            try:
                if self.call("GET", "/v1/health")[0] == 200:
                    return
            except OSError:
                time.sleep(0.05)
        self.process.kill()
        raise RuntimeError("server did not become healthy")

    def __enter__(self):
        return self

    def __exit__(self, error_type, *unused):
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)
            try:
                self.process.wait(20)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        # Sanitizer builds report findings through a non-zero exit code.
        if error_type is None:
            assert self.process.returncode == 0, f"server exit code {self.process.returncode}"

    def connect(self) -> socket.socket:
        return socket.create_connection(("127.0.0.1", self.port), 10)

    def call(self, method, path, body=None, headers="", declared_length=None):
        data = body if isinstance(body, bytes) else b"" if body is None else json.dumps(body).encode()
        length = len(data) if declared_length is None else declared_length
        head = (f"{method} {path} HTTP/1.1\r\nHost: test\r\nX-API-Key: {KEY}\r\n"
                f"Content-Type: application/json\r\nContent-Length: {length}\r\n{headers}\r\n")
        with self.connect() as sock:
            sock.sendall(head.encode() + data)
            sock.shutdown(socket.SHUT_WR)
            raw = b""
            while chunk := sock.recv(65536):
                raw += chunk
        header, _, payload = raw.partition(b"\r\n\r\n")
        return int(header.split()[1]), json.loads(payload)


def concurrent_requests_keep_their_own_status(directory):
    with Server(directory, "--workers", "16") as server:
        for text in ("a", "b"):
            assert server.call("POST", "/v1/nodes", {"text": text})[0] == 201
        wrong = []

        def writer(index):
            for _ in range(60):
                target = 999999 if index % 2 else 1
                try:
                    status, body = server.call("POST", "/v1/edges", {"from": 0, "to": target})
                    ok = (status == 400 and body == MISSING_ENDPOINT) if index % 2 else status == 201
                except Exception as error:  # Corrupt responses are failures too.
                    ok, status, body = False, None, repr(error)
                if not ok:
                    wrong.append((index % 2, status, body))

        threads = [threading.Thread(target=writer, args=(i,)) for i in range(16)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        assert not wrong, f"{len(wrong)} wrong responses, e.g. {wrong[:2]}"
        assert server.call("GET", "/v1/metrics")[1]["edge_count"] == 8 * 60


def json_text_is_stored_exactly(directory):
    text = 'line1\nline2\ttab "quoted" back\\slash caf\u00e9 \u65e5\u672c \U0001f600'
    with Server(directory) as server:
        for path in ("/v1/nodes", "/v1/facts"):
            status, created = server.call("POST", path, {"text": text, "source": text})
            assert status == 201, (path, status, created)
            stored = server.call("GET", f"/v1/nodes/{created['id']}")[1]
            assert stored["content"] == text, (path, stored["content"])
            assert stored["metadata"]["source"] == text, (path, stored["metadata"])


def nested_fields_are_not_request_fields(directory):
    with Server(directory) as server:
        status, created = server.call("POST", "/v1/nodes", {"extra": {"text": "inner"}, "text": "outer"})
        assert status == 201, (status, created)
        assert server.call("GET", f"/v1/nodes/{created['id']}")[1]["content"] == "outer"


def malformed_json_is_rejected_without_a_write(directory):
    with Server(directory) as server:
        for path in ("/v1/nodes", "/v1/facts", "/v1/nodes/bulk"):
            status, body = server.call("POST", path, b'%% "text": "x", "count": 1')
            assert (status, body["error"]) == (400, "invalid_json"), (path, status, body)
        retry = "Idempotency-Key: retry-1\r\n"
        status, body = server.call("POST", "/v1/nodes", b'{"text":"hello wor', retry, declared_length=200)
        assert status == 400, (status, body)
        assert server.call("GET", "/v1/metrics")[1]["node_count"] == 0
        assert server.call("POST", "/v1/nodes", {"text": "hello world"}, retry)[0] == 201


def idle_connections_do_not_stop_the_server(directory):
    with Server(directory, "--workers", "4", "--queue-capacity", "1024", nofile=128) as server:
        idle = []
        try:
            for _ in range(300):
                try:
                    idle.append(server.connect())
                except OSError:
                    break
            time.sleep(0.5)
            assert server.process.poll() is None, f"server exited with {server.process.returncode}"
        finally:
            for sock in idle:
                sock.close()
        deadline = time.monotonic() + 10
        status = None
        while status != 201 and time.monotonic() < deadline:
            try:
                status = server.call("POST", "/v1/nodes", {"text": "after pressure"})[0]
            except (OSError, IndexError):
                pass
            time.sleep(0.05)
        assert status == 201, f"server did not recover: {status}"
        assert server.call("POST", "/v1/admin/checkpoint")[0] == 200


def incomplete_body_is_rejected_even_when_it_parses(directory):
    with Server(directory) as server:
        status, body = server.call("POST", "/v1/nodes", b'{"text":"hello"}', declared_length=200)
        assert (status, body["error"]) == (400, "incomplete_request"), (status, body)
        assert server.call("GET", "/v1/metrics")[1]["node_count"] == 0


def unknown_evidence_labels_are_rejected(directory):
    with Server(directory) as server:
        for text in ("a", "b"):
            assert server.call("POST", "/v1/nodes", {"text": text})[0] == 201
        for path in ("/v1/edges", "/v1/edges/provenance"):
            for field, value in (("origin", "infered"), ("origin", 5), ("origin", ["inferred"]),
                                 ("role", "contradcts"), ("role", {"name": "causal"})):
                status, body = server.call("POST", path, {"from": 0, "to": 1, field: value})
                assert (status, body["error"]) == (400, f"invalid_{field}"), (path, field, value, status, body)
        assert server.call("GET", "/v1/metrics")[1]["edge_count"] == 0
        status, body = server.call("POST", "/v1/edges/provenance",
                                   {"from": 0, "to": 1, "origin": "Inferred", "role": "contradicts"})
        assert (status, body["origin"], body["role"]) == (201, "inferred", "contradicts"), (status, body)
        status, body = server.call("POST", "/v1/edges/provenance", {"from": 0, "to": 1, "origin": None})
        assert (status, body["origin"], body["role"]) == (201, "observed", "causal"), (status, body)


def write_database(directory, nodes, edges):
    """Writes a checkpoint with these node IDs and (id, from, to, role) edges."""
    def frame(*fields):
        payload = "\t".join(map(str, fields)).encode()
        checksum = 1469598103934665603
        for byte in payload:
            checksum = ((checksum ^ byte) * 1099511628211) % 2**64
        return f"{len(payload)}|{checksum}|".encode() + payload + b"\n"

    live = 2**64 - 1
    vector = ",".join(["1"] + ["0"] * 7)
    frames = [frame("DATA_NODE", i, 1, live, 0, 0, 0, 0, 0, f"node {i}".encode().hex(), vector, "")
              for i in nodes]
    frames += [frame("DATA_EDGE", i, a, b, 0, role, 0.9, 2, live, "") for i, a, b, role in edges]
    pathlib.Path(directory, "graphene.data").write_bytes(b"".join(frames))


def reads_cover_every_record_after_deletes(directory):
    causal = 4
    write_database(directory, (0, 1, 700, 701),
                   ((0, 0, 1, causal), (700, 1, 700, causal), (701, 700, 701, causal)))
    with Server(directory) as server:
        found = server.call("POST", "/v1/retrieve/temporal", {})[1]
        assert [row["id"] for row in found["results"]] == [0, 1, 700, 701], found
        report = server.call("POST", "/v1/admin/validate/provenance")[1]
        assert (report["edges_checked"], report["missing_evidence"]) == (3, 3), report
        assert server.call("POST", "/v1/admin/lattice/quality")[1]["node_count"] == 4
        bundle = server.call("POST", "/v1/retrieve/bundle", {"anchor": 0, "max_hops": 3})[1]
        assert {target["target"] for target in bundle["targets"]} == {1, 700, 701}, bundle


def bundle_cost_follows_the_neighbourhood(directory):
    """Unrelated edges must not slow a bundle, and contradictions stay attached."""
    causal, contradicts = 4, 5
    fan = [(i, 0, i + 1, causal) for i in range(300)]
    attached = [(300, 500, 7, contradicts), (301, 7, 501, contradicts), (302, 502, 503, contradicts)]
    unrelated = [(i, 502, 503, causal) for i in range(303, 40000)]
    write_database(directory, range(504), fan + attached + unrelated)
    with Server(directory) as server:
        started = time.monotonic()
        bundle = server.call("POST", "/v1/retrieve/bundle", {"anchor": 0, "max_hops": 1})[1]
        elapsed = time.monotonic() - started
        found = {target["target"]: [edge["edge"] for edge in target["attached_contradictions"]]
                 for target in bundle["targets"]}
        assert found == {node: [300, 301] if node == 7 else [] for node in range(1, 301)}, found
        assert elapsed < 1, f"bundle took {elapsed:.2f}s"


def slow_clients_do_not_block_other_requests(directory):
    with Server(directory, "--workers", "2", "--queue-capacity", "32") as server:
        slow = [server.connect() for _ in range(8)]
        stop = threading.Event()

        def drip():
            for sock in slow:
                sock.sendall(b"GET /v1/health HTTP/1.1\r\nX-Slow: ")
            while not stop.wait(0.2):
                for sock in slow:
                    try:
                        sock.sendall(b"a")
                    except OSError:
                        return

        thread = threading.Thread(target=drip)
        thread.start()
        try:
            time.sleep(0.5)
            for _ in range(5):
                started = time.monotonic()
                assert server.call("GET", "/v1/health")[0] == 200
                assert time.monotonic() - started < 2, "health check waited for slow clients"
        finally:
            stop.set()
            thread.join()
            for sock in slow:
                sock.close()


def full_connection_table_evicts_the_oldest(directory):
    with Server(directory, "--workers", "2", "--queue-capacity", "16") as server:
        idle = [server.connect() for _ in range(16)]
        try:
            time.sleep(1.5)
            started = time.monotonic()
            assert server.call("GET", "/v1/health")[0] == 200
            assert time.monotonic() - started < 2, "idle connections blocked a new request"
        finally:
            for sock in idle:
                sock.close()


def dripping_request_hits_the_total_deadline(directory):
    with Server(directory, "--request-timeout-seconds", "2") as server:
        with server.connect() as sock:
            sock.settimeout(0.2)
            started = time.monotonic()
            reply = b""
            while not reply and time.monotonic() - started < 8:
                try:
                    sock.sendall(b"a")
                    reply = sock.recv(4096)
                except socket.timeout:
                    pass
            assert b" 408 " in reply.split(b"\r\n")[0], reply
            assert time.monotonic() - started < 5


failures = 0
for check in (concurrent_requests_keep_their_own_status, json_text_is_stored_exactly,
              nested_fields_are_not_request_fields, malformed_json_is_rejected_without_a_write,
              idle_connections_do_not_stop_the_server,
              incomplete_body_is_rejected_even_when_it_parses, unknown_evidence_labels_are_rejected,
              reads_cover_every_record_after_deletes, bundle_cost_follows_the_neighbourhood,
              slow_clients_do_not_block_other_requests,
              full_connection_table_evicts_the_oldest, dripping_request_hits_the_total_deadline):
    with tempfile.TemporaryDirectory(prefix="graphenedb-critical-") as work:
        try:
            check(work)
            print(f"PASS {check.__name__}")
        except Exception:
            failures += 1
            print(f"FAIL {check.__name__}")
            traceback.print_exc(limit=1, file=sys.stdout)
sys.exit(1 if failures else 0)
