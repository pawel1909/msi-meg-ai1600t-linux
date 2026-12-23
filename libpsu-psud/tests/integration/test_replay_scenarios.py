"""psud resilience scenarios on the simulator.

Usage: python3 -I test_replay_scenarios.py PSUD [REF_PSUD]

REF_PSUD (optional) is psud 1.2.0; if given, we also check that the old
version still works on a database migrated by 1.3.0.
"""
import json
import os
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import psudtest as T  # noqa: E402

PSUD = None
REF_PSUD = None
PORT = 19411


def scenario(name):
    return os.path.join(T.SYNTHETIC, name)


def test_disconnect_10s():
    with T.Psud(PSUD, PORT, scenario("disconnect-10s.txt")).wait_ready() as d:
        deadline = time.monotonic() + 3
        while not T.get_json(PORT, "/api/v1/telemetry/latest")["connected"]:
            T.check(time.monotonic() < deadline, "no first sample")
            time.sleep(0.05)
        seen_disconnected = False
        seen_restored = False
        # Reconnect delays as in 1.2.0: 1, 2, 4, 8 s -> back about 15 s after
        # a disconnect lasting 10 s.
        deadline = time.monotonic() + 25
        while time.monotonic() < deadline:
            latest = T.get_json(PORT, "/api/v1/telemetry/latest")
            if not latest["connected"]:
                seen_disconnected = True
                # The last known sample stays available (as in 1.2.0).
                T.check(latest["telemetry"] is not None, "telemetry lost during outage")
            elif seen_disconnected:
                seen_restored = True
                break
            time.sleep(0.25)
        T.check(seen_disconnected, "API never reported connected:false")
        T.check(seen_restored, "connection not restored after 10 s outage")
    log = d.read_log()
    T.check("PSU unavailable: PSU disconnected" in log, "missing outage log")
    T.check("PSU connection restored" in log, "missing restore log")
    rows = d.query("SELECT timestamp_utc FROM telemetry ORDER BY id")
    gaps = [b[0] - a[0] for a, b in zip(rows, rows[1:])]
    T.check(max(gaps) >= 9, "expected a >= 9 s gap in stored samples, got %s" % max(gaps))
    T.check(T.counters(log, "reconnects") >= 1, "reconnect not counted")


def test_timeouts():
    with T.Psud(PSUD, PORT, scenario("timeouts.txt")).wait_ready() as d:
        deadline = time.monotonic() + 15
        connected_after = False
        time.sleep(2)
        while time.monotonic() < deadline:
            # A series of timeouts is one outage: reconnect after 1, 2 and 4 s.
            if T.get_json(PORT, "/api/v1/telemetry/latest")["connected"] and \
                    "connection restored" in d.read_log():
                connected_after = True
                break
            time.sleep(0.25)
    log = d.read_log()
    T.check(connected_after, "not reconnected after timeout series:\n" + log)
    T.check(T.counters(log, "timeouts") == 3, "expected 3 timeouts:\n" + log)


def test_bad_frame_every_10():
    with T.Psud(PSUD, PORT, scenario("bad-frame-every-10.txt")).wait_ready() as d:
        time.sleep(6)
        log_running = d.read_log()
    log = d.read_log()
    protocol = T.counters(log, "protocol")
    reads = T.counters(log, "reads")
    T.check(protocol is not None and protocol >= 2, "protocol errors not counted:\n" + log)
    T.check(reads >= 9 * protocol - 9, "too few good reads: %s vs %s" % (reads, protocol))
    T.check("invalid PSU response frame" in log_running, "missing protocol error log")
    count = d.query("SELECT COUNT(*) FROM telemetry")[0][0]
    T.check(count == reads, "stored %d samples, read %d" % (count, reads))


def test_quality_flags():
    with T.Psud(PSUD, PORT, scenario("out-of-range.txt"), sample_ms=100).wait_ready() as d:
        time.sleep(1.5)
        history = T.get_json(PORT, "/api/v1/telemetry/history?limit=100")
    rows = d.query("SELECT total_power_w, voltage_12v, voltage_5v, quality FROM telemetry ORDER BY id")
    by_case = {}
    for power, v12, v5, quality in rows:
        if power > 4000:
            by_case["power"] = quality
        elif v12 < 11.3:
            by_case["v12"] = quality
        elif v5 < 1:
            by_case["v5"] = quality
        else:
            by_case.setdefault("ok", set()).add(quality)
    T.check(by_case["power"] == 0x0001 | (0x001 << 8), "power quality %r" % by_case["power"])
    T.check(by_case["v5"] == 0x0001 | (0x020 << 8), "5V quality %r" % by_case["v5"])
    T.check(by_case["v12"] == 0x0004 | (0x008 << 20), "12V warn quality %r" % by_case["v12"])
    T.check(by_case["ok"] == {0}, "good samples flagged: %r" % by_case["ok"])
    T.check(all("quality" in row for row in history["telemetry"]), "history rows without quality")


def test_nak_skipped():
    with T.Psud(PSUD, PORT, scenario("nak.txt")).wait_ready() as d:
        time.sleep(2.5)
    log = d.read_log()
    T.check(T.counters(log, "nak") == 1, "NAK not counted:\n" + log)
    T.check(T.counters(log, "reconnects") == 0, "NAK must not force reconnect")
    zero = d.query("SELECT COUNT(*) FROM telemetry WHERE total_power_w=0")[0][0]
    T.check(zero == 0, "NAK stored as a 0 W sample")


def test_late_response_default_and_options():
    with T.Psud(PSUD, PORT, scenario("late-response.txt")).wait_ready() as d:
        time.sleep(6)
    log_default = d.read_log()
    with T.Psud(PSUD, PORT, scenario("late-response.txt"),
                extra=("--usb-drain", "--usb-retry")).wait_ready() as d:
        time.sleep(3)
    log_options = d.read_log()
    # 1.2.0: timeout -> reconnect, and the handshake gets the late frame.
    T.check(T.counters(log_default, "timeouts") >= 1, "no timeout in default mode")
    T.check(T.counters(log_default, "init_failures") >= 1,
            "stale frame should break the handshake in default mode:\n" + log_default)
    T.check("usb-drain, usb-retry" in log_options, "options not reported in start log")
    T.check(T.counters(log_options, "reconnects") == 0, "options did not avoid reconnect")
    T.check(T.counters(log_options, "drained") == 1, "stale frame not drained")
    T.check(T.counters(log_options, "retries") == 1, "retry not counted")


def test_raw_frame_capture():
    with T.Psud(PSUD, PORT, scenario("idle.txt"),
                extra=("--capture-raw-frames", "5")).wait_ready() as d:
        time.sleep(2.0)
        capture = T.get_json(PORT, "/api/v1/debug/raw-frames")
    T.check(capture["capture_limit"] == 5, "limit")
    T.check(capture["handshake"]["hex"].startswith("fa51"), "handshake not captured")
    T.check(len(capture["frames"]) == 5, "expected 5 frames")
    frame = capture["frames"][-1]
    T.check(frame["hex"].startswith("51e0") and len(frame["hex"]) == 128, "frame hex")
    T.check(frame["decoded"]["layout"] == "A", "decoded values missing")
    rows = d.query("SELECT kind, COUNT(*) FROM raw_frames GROUP BY kind")
    kinds = dict(rows)
    T.check(kinds.get("handshake") == 1 and kinds.get("telemetry", 0) >= 5,
            "raw_frames not persisted: %r" % kinds)
    # Without the option the endpoint is disabled.
    with T.Psud(PSUD, PORT, scenario("idle.txt")).wait_ready():
        status, _, body, _ = T.http_get(PORT, "/api/v1/debug/raw-frames")
    T.check(status == 404 and b"disabled" in body, "debug endpoint should be disabled")


def test_simulation_guard():
    # A database with "hardware" data (no marker, as from 1.2.0): simulation refuses.
    with T.Psud(PSUD, PORT, scenario("idle.txt")).wait_ready() as d:
        time.sleep(1)
        source = T.get_json(PORT, "/api/v1/telemetry/latest")["source"]
    T.check(source == "simulated", "source field")
    db = d.database
    simulated = subprocess.run([PSUD, "--database", db, "--port", str(PORT), "--log-stderr"],
                               capture_output=True, timeout=10)
    T.check(simulated.returncode != 0, "hardware mode accepted a simulated database")
    T.check(b"refusing to store hardware data" in simulated.stderr, simulated.stderr)

    hw_db = os.path.join(d.tmp, "hw.db")
    import sqlite3
    connection = sqlite3.connect(hw_db)
    connection.executescript(
        "CREATE TABLE telemetry (id INTEGER PRIMARY KEY,timestamp_utc INTEGER NOT NULL,"
        "total_power_w REAL NOT NULL,efficiency_percent REAL NOT NULL,temperature_c REAL NOT NULL,"
        "voltage_12v REAL NOT NULL,current_12v REAL NOT NULL,voltage_5v REAL NOT NULL,"
        "current_5v REAL NOT NULL,voltage_3v3 REAL NOT NULL,current_3v3 REAL NOT NULL,"
        "fan_rpm REAL NOT NULL);"
        "INSERT INTO telemetry VALUES(1,1700000000,100,90,40,12,8,5,1,3.3,1,700);")
    connection.close()
    result = subprocess.run([PSUD, "--database", hw_db, "--port", str(PORT), "--log-stderr",
                             "--simulate", scenario("idle.txt")],
                            capture_output=True, timeout=10)
    T.check(result.returncode != 0, "simulation accepted a database with real data")
    T.check(b"refusing to store simulated data" in result.stderr, result.stderr)
    connection = sqlite3.connect(hw_db)
    T.check(connection.execute("SELECT COUNT(*) FROM telemetry").fetchone()[0] == 1,
            "real data modified")
    connection.close()


def test_flush_interval_guard():
    with T.Psud(PSUD, PORT, scenario("idle.txt"), sample_ms=100,
                flush_seconds=3600).wait_ready() as d:
        log = d.read_log()
    T.check("using 204 s instead" in log, "unsafe flush interval not shortened:\n" + log)


def test_old_daemon_reads_new_database():
    if REF_PSUD is None:
        raise T.Skipped("missing REF_PSUD (path to psud 1.2.0)")
    with T.Psud(PSUD, PORT, scenario("idle.txt")).wait_ready() as d:
        time.sleep(1.5)
    # The old version on a migrated database (no PSU: just the API and schema).
    copy = os.path.join(d.tmp, "copy.db")
    shutil.copy(d.database, copy)
    with T.Psud(REF_PSUD, PORT, database=copy, legacy=True).wait_ready() as old:
        history = T.get_json(PORT, "/api/v1/telemetry/history?limit=10")
        total = T.get_json(PORT, "/api/v1/energy/total")
    T.check(len(history["telemetry"]) > 0, "old psud cannot read migrated history")
    T.check("energy" in total, "old psud energy/total")
    T.check(old.process.returncode == 0, "old psud did not exit cleanly")


def main():
    global PSUD, REF_PSUD
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    PSUD = os.path.abspath(sys.argv[1])
    REF_PSUD = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else None
    return T.run([
        test_disconnect_10s,
        test_timeouts,
        test_bad_frame_every_10,
        test_quality_flags,
        test_nak_skipped,
        test_late_response_default_and_options,
        test_raw_frame_capture,
        test_simulation_guard,
        test_flush_interval_guard,
        test_old_daemon_reads_new_database,
    ])


if __name__ == "__main__":
    sys.exit(main())
