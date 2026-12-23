"""Shared tools of the psud integration tests.

Python standard library only. psud is run in
simulation mode on a database in a temporary directory and on a test port, so
the tests never touch USB, /var/lib/psud or a running service.
"""
import json
import os
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SYNTHETIC = os.path.join(HERE, "..", "fixtures", "synthetic")


class Failure(Exception):
    pass


def check(condition, message):
    if not condition:
        raise Failure(message)


def http_get(port, target, timeout=5.0, raw_request=None):
    """Returns (status, header text, body bytes, time_s)."""
    start = time.monotonic()
    with socket.create_connection(("127.0.0.1", port), timeout=timeout) as sock:
        request = raw_request or (
            "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n" % target
        ).encode()
        sock.sendall(request)
        chunks = []
        while True:
            data = sock.recv(65536)
            if not data:
                break
            chunks.append(data)
    elapsed = time.monotonic() - start
    response = b"".join(chunks)
    head, _, body = response.partition(b"\r\n\r\n")
    status_line = head.split(b"\r\n", 1)[0].decode()
    status = int(status_line.split()[1]) if status_line else 0
    return status, head.decode(), body, elapsed


def get_json(port, target, timeout=5.0):
    status, _, body, _ = http_get(port, target, timeout)
    check(status == 200, "%s: HTTP %d %r" % (target, status, body[:200]))
    return json.loads(body)


class Psud:
    """Runs psud as a child process and collects its log (stderr)."""

    def __init__(self, psud, port, scenario=None, database=None,
                 extra=(), sample_ms=200, flush_seconds=30, legacy=False):
        self.port = port
        self.tmp = tempfile.mkdtemp(prefix="psud-it-")
        self.database = database or os.path.join(self.tmp, "telemetry.db")
        self.log_path = os.path.join(self.tmp, "psud.log")
        args = [psud, "--database", self.database, "--port", str(port),
                "--sample-ms", str(sample_ms), "--flush-seconds",
                str(flush_seconds)]
        if not legacy:
            # psud <= 1.2.0 does not know --log-stderr (comparison measurement).
            args.append("--log-stderr")
        if scenario is not None:
            args += ["--simulate", scenario]
        args += list(extra)
        self.args = args
        self.log = open(self.log_path, "wb")
        self.process = subprocess.Popen(args, stdout=self.log, stderr=self.log)

    def wait_ready(self, timeout=5.0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.process.poll() is not None:
                raise Failure("psud exited early:\n" + self.read_log())
            try:
                http_get(self.port, "/api/v1/telemetry/latest", timeout=0.5)
                return self
            except OSError:
                time.sleep(0.05)
        raise Failure("psud did not start:\n" + self.read_log())

    def stop(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.log.close()
        return self.process.returncode

    def read_log(self):
        if not self.log.closed:
            self.log.flush()
        with open(self.log_path, "rb") as handle:
            return handle.read().decode(errors="replace")

    def query(self, sql):
        connection = sqlite3.connect("file:%s?mode=ro" % self.database, uri=True)
        try:
            return connection.execute(sql).fetchall()
        finally:
            connection.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.stop()


def counters(log_text, name):
    """Latest value of a counter from the 'counters...' line of the psud log."""
    value = None
    for line in log_text.splitlines():
        if "counters" in line:
            for item in line.split():
                if item.startswith(name + "="):
                    value = int(item.split("=", 1)[1])
    return value


class Skipped(Exception):
    """The test was not run (status NOT TESTED, not PASS)."""


def run(tests):
    failed = 0
    for test in tests:
        name = test.__name__
        start = time.monotonic()
        try:
            test()
            print("[PASS] %s (%.1f s)" % (name, time.monotonic() - start))
        except Skipped as exc:
            print("[NOT TESTED] %s: %s" % (name, exc))
        except Exception as exc:  # noqa: BLE001 - report every error
            failed += 1
            print("[FAIL] %s: %s" % (name, exc))
    sys.stdout.flush()
    return 1 if failed else 0
