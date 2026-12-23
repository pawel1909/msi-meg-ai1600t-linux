"""Measurement sessions on a running psud (simulator).

Usage: python3 -I test_sessions.py BUILD_DIR [REF_PSUD_17]

Temporary databases, test ports 19480-19484. No USB, no /var/lib/psud,
without a running service. Synthetic data (NOT a hardware test):
  - start/stop over HTTP and psuctl, two sessions, session statistics equal
    with an independent Python computation from the telemetry table, comparison
    of sessions (API and psuctl session compare), list and profiles;
  - write attempts "from a browser" (foreign Origin, form without the header
    X-PSU-Client, text/plain, Sec-Fetch-Site: cross-site, foreign Host)
    are rejected and nothing reaches the database;
  - --api-read-only: reading works, writing gives 403, psuctl exits with 2;
  - a session continues across a psud restart (metadata in the database);
  - optional REF_PSUD_17 (psud 1.7.0): the old version reads a v5 database and
    does not change user_version or the sessions table.
"""
import json
import os
import shutil
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import psudtest as T  # noqa: E402

BUILD = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build")
PSUD = os.path.join(BUILD, "psud")
PSUCTL = os.path.join(BUILD, "psuctl")
REF_17 = sys.argv[2] if len(sys.argv) > 2 and sys.argv[2] else None
PORT = 19480
TMP = tempfile.mkdtemp(prefix="psud-sessions-")
FIELDS = ["total_power_w", "efficiency_percent", "temperature_c", "voltage_12v",
          "current_12v", "voltage_5v", "current_5v", "voltage_3v3", "current_3v3",
          "fan_rpm"]


def request(port, method, target, body=None, headers=None, host=None):
    """Raw HTTP request; returns (status, JSON object or None)."""
    payload = b"" if body is None else body.encode()
    lines = ["%s %s HTTP/1.1" % (method, target),
             "Host: %s" % (host or "127.0.0.1:%d" % port), "Connection: close"]
    for name, value in (headers or {}).items():
        lines.append("%s: %s" % (name, value))
    if body is not None:
        lines.append("Content-Length: %d" % len(payload))
    raw = ("\r\n".join(lines) + "\r\n\r\n").encode() + payload
    status, _, data, _ = T.http_get(port, target, raw_request=raw)
    try:
        return status, json.loads(data)
    except ValueError:
        return status, None


def client_post(port, target, body="{}", client="integration-test"):
    return request(port, "POST", target, body,
                   {"X-PSU-Client": client, "Content-Type": "application/json"})


def psuctl(*args, port=PORT, expect=0):
    result = subprocess.run([PSUCTL, "--port", str(port)] + list(args),
                            capture_output=True, text=True, timeout=30)
    T.check(result.returncode == expect,
            "psuctl %s: exit %d (expected %d)\n%s\n%s" % (
                " ".join(args), result.returncode, expect, result.stdout, result.stderr))
    return result.stdout


def sessions_rows(database):
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        connection.row_factory = sqlite3.Row
        return [dict(row) for row in connection.execute("SELECT * FROM sessions ORDER BY id")]
    finally:
        connection.close()


def expected_stats(database, start, stop, period):
    """Independent statistics from raw samples (without hard flags)."""
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        rows = connection.execute(
            "SELECT %s FROM telemetry WHERE timestamp_utc BETWEEN ? AND ? AND (quality & 11)=0"
            % ",".join(FIELDS), (start, stop)).fetchall()
    finally:
        connection.close()
    result = {"samples": len(rows)}
    for index, name in enumerate(FIELDS):
        values = [row[index] for row in rows]
        result[name] = (sum(values) / len(values), min(values), max(values)) if values else None
    result["energy_wh"] = sum(row[0] for row in rows) * period / 3600.0
    return result


def close(a, b, tolerance=1e-6):
    return abs(a - b) <= tolerance * max(1.0, abs(b))


def test_lifecycle_and_stats():
    scenario = os.path.join(T.SYNTHETIC, "load-ramp.txt")
    database = os.path.join(TMP, "lifecycle.db")
    with T.Psud(PSUD, PORT, scenario=scenario, database=database,
                sample_ms=200).wait_ready() as psud:
        current = T.get_json(PORT, "/api/v1/sessions/current")
        T.check(current["session"] is None and current["writable"] is True, current)
        status, body = client_post(PORT, "/api/v1/sessions/start",
                                   json.dumps({"profile": "benchmark", "name": "Ramp A",
                                               "note": "pierwsza\ndruga linia"}))
        T.check(status == 200 and body["session"]["id"] == 1, (status, body))
        time.sleep(3.0)
        status, body = client_post(PORT, "/api/v1/sessions/start", "{}")
        T.check(status == 409 and body["active_session_id"] == 1, (status, body))
        status, body = client_post(PORT, "/api/v1/sessions/stop", '{"note":"ok"}')
        T.check(status == 200 and body["session"]["active"] is False, (status, body))
        time.sleep(1.1)
        out = psuctl("session", "start", "--profile", "my-render", "--name", "Ramp B")
        T.check("Session started" in out and "#2" in out, out)
        time.sleep(3.0)
        out = psuctl("session", "stop")
        T.check("Session stopped" in out, out)
        listing = T.get_json(PORT, "/api/v1/sessions")
        T.check([s["id"] for s in listing["sessions"]] == [2, 1], listing)
        profiles = T.get_json(PORT, "/api/v1/sessions/profiles")
        T.check({p["profile"] for p in profiles["used"]} == {"benchmark", "my-render"}, profiles)
        log = psud.read_log()
    T.check(psud.process.returncode == 0, "psud exit %r\n%s" % (psud.process.returncode, log))
    rows = sessions_rows(database)
    T.check(len(rows) == 2, rows)
    T.check(rows[0]["start_client"] == "integration-test" and rows[1]["start_client"] == "psuctl",
            rows)
    T.check(rows[0]["note"] == "ok" and rows[0]["source"] == "simulated", rows)

    # Restart on the same database: all samples are already stored (flush at
    # shutdown), session statistics = the Python computation.
    idle = os.path.join(T.SYNTHETIC, "idle.txt")
    with T.Psud(PSUD, PORT + 1, scenario=idle, database=database,
                sample_ms=200).wait_ready():
        for row in rows:
            detail = T.get_json(PORT + 1, "/api/v1/sessions/%d" % row["id"])
            stats = detail["stats"]
            want = expected_stats(database, row["start_utc"], row["stop_utc"], 0.2)
            T.check(stats["resolution"] == "raw", stats)
            T.check(want["samples"] > 5 and stats["valid_samples"] == want["samples"],
                    (stats["valid_samples"], want["samples"]))
            for name in FIELDS:
                got = stats["fields"][name]
                avg, low, high = want[name]
                # The API gives 6 significant digits (%.6g, like the other endpoints).
                T.check(close(got["avg"], avg, 1e-5) and close(got["min"], low, 1e-5) and
                        close(got["max"], high, 1e-5), (name, got, want[name]))
            T.check(close(stats["energy_wh"], want["energy_wh"], 1e-8),
                    (stats["energy_wh"], want["energy_wh"]))
        compare = T.get_json(PORT + 1, "/api/v1/sessions/compare?ids=2,1")
        T.check([item["session"]["id"] for item in compare["sessions"]] == [2, 1], compare)
        out = psuctl("session", "compare", "1", "2", port=PORT + 1)
        T.check("Energy [Wh]" in out and "#1 Benchmark" in out, out)
        out = psuctl("session", "show", "1", port=PORT + 1)
        T.check("Ramp A" in out and "Note:       ok" in out and "Power" in out, out)
        out = psuctl("sessions", "--profile", "benchmark", port=PORT + 1)
        T.check("Ramp A" in out and "Ramp B" not in out, out)


def test_browser_style_writes_rejected():
    scenario = os.path.join(T.SYNTHETIC, "idle.txt")
    with T.Psud(PSUD, PORT + 2, scenario=scenario).wait_ready() as psud:
        port = PORT + 2
        attempts = [
            # An HTML form from a foreign page (simple POST, no preflight).
            ({"Content-Type": "application/x-www-form-urlencoded",
              "Origin": "http://evil.example"}, "profile=gaming", None),
            # fetch() without CORS mode: text/plain, no X-PSU-Client header.
            ({"Content-Type": "text/plain", "Origin": "http://evil.example"}, "{}", None),
            # Header present (after a successful preflight, if there was one), foreign Origin.
            ({"X-PSU-Client": "web", "Content-Type": "application/json",
              "Origin": "http://evil.example"}, "{}", None),
            ({"X-PSU-Client": "web", "Content-Type": "application/json",
              "Origin": "null"}, "{}", None),
            ({"X-PSU-Client": "web", "Content-Type": "application/json",
              "Sec-Fetch-Site": "cross-site"}, "{}", None),
            # DNS rebinding: obcy Host.
            ({"X-PSU-Client": "web", "Content-Type": "application/json"}, "{}",
             "evil.example:%d" % port),
            # JSON body without a JSON Content-Type.
            ({"X-PSU-Client": "web", "Content-Type": "text/plain"}, "{}", None),
        ]
        for headers, body, host in attempts:
            status, data = request(port, "POST", "/api/v1/sessions/start", body, headers, host)
            T.check(status in (403, 415), "accepted %r: %d %r" % (headers, status, data))
        # The CORS preflight gets no approval (no Access-Control-Allow-*).
        raw = ("OPTIONS /api/v1/sessions/start HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n"
               "Origin: http://evil.example\r\nAccess-Control-Request-Method: POST\r\n"
               "Access-Control-Request-Headers: x-psu-client,content-type\r\n\r\n" % port)
        status, head, _, _ = T.http_get(port, "/", raw_request=raw.encode())
        T.check(status == 405 and "Access-Control-Allow" not in head, (status, head))
        T.check(T.get_json(port, "/api/v1/sessions")["count"] == 0, "session created")
        # A local client with a localhost Origin passes.
        status, data = request(port, "POST", "/api/v1/sessions/start", "{}",
                               {"X-PSU-Client": "web-local", "Content-Type": "application/json",
                                "Origin": "http://localhost:%d" % port})
        T.check(status == 200, (status, data))
        database = psud.database
    T.check(len(sessions_rows(database)) == 1, sessions_rows(database))


def test_read_only_and_restart():
    scenario = os.path.join(T.SYNTHETIC, "idle.txt")
    database = os.path.join(TMP, "readonly.db")
    with T.Psud(PSUD, PORT + 3, scenario=scenario, database=database).wait_ready():
        status, _ = client_post(PORT + 3, "/api/v1/sessions/start", '{"profile":"idle"}')
        T.check(status == 200, status)
    # The active session survived the restart; a read-only psud will not
    # stop it but shows it.
    with T.Psud(PSUD, PORT + 3, scenario=scenario, database=database,
                extra=["--api-read-only"]).wait_ready() as psud:
        current = T.get_json(PORT + 3, "/api/v1/sessions/current")
        T.check(current["writable"] is False and current["session"]["active"], current)
        status, body = client_post(PORT + 3, "/api/v1/sessions/stop")
        T.check(status == 403 and "read-only" in body["error"], (status, body))
        psuctl("session", "stop", port=PORT + 3, expect=2)
        out = psuctl("session", port=PORT + 3)
        T.check("Idle" in out, out)
        T.check("API read-only" in psud.read_log(), psud.read_log())
    rows = sessions_rows(database)
    T.check(len(rows) == 1 and rows[0]["stop_utc"] is None, rows)


def test_old_daemon_reads_v5_database():
    if REF_17 is None:
        raise T.Skipped("missing REF_PSUD_17 (psud 1.7.0)")
    database = os.path.join(TMP, "lifecycle.db")
    if not os.path.exists(database):
        raise T.Skipped("missing database from test_lifecycle_and_stats")
    copy = os.path.join(TMP, "old-1.7.db")
    shutil.copy(database, copy)
    before = sessions_rows(copy)
    scenario = os.path.join(T.SYNTHETIC, "idle.txt")
    with T.Psud(REF_17, PORT + 4, scenario=scenario, database=copy).wait_ready() as old:
        history = T.get_json(PORT + 4, "/api/v1/telemetry/history?limit=10")
        events = T.get_json(PORT + 4, "/api/v1/events")
        status, _, _, _ = T.http_get(PORT + 4, "/api/v1/sessions")
    T.check(len(history["telemetry"]) > 0, history)
    T.check("events" in events, events)
    T.check(status == 404, "psud 1.7.0 has no /sessions: %d" % status)
    T.check(old.process.returncode == 0, "exit %r" % old.process.returncode)
    connection = sqlite3.connect(copy)
    version = connection.execute("PRAGMA user_version").fetchone()[0]
    connection.close()
    T.check(version == 5, "psud 1.7.0 changed user_version to %d" % version)
    T.check(sessions_rows(copy) == before, "psud 1.7.0 modified sessions")


if __name__ == "__main__":
    for binary in (PSUD, PSUCTL):
        if not os.access(binary, os.X_OK):
            print("missing %s" % binary)
            sys.exit(1)
    socket.setdefaulttimeout(10)
    try:
        status = T.run([test_lifecycle_and_stats, test_browser_style_writes_rejected,
                        test_read_only_and_restart, test_old_daemon_reads_v5_database])
    finally:
        shutil.rmtree(TMP, ignore_errors=True)
    sys.exit(status)
