"""Aggregates, backfill, /telemetry/aggregate, export, retention, /storage.

Usage: python3 -I test_data_management.py BUILD_DIR [REF_PSUD_1_2_0] [REF_PSUD_1_4_0]

Temporary databases, test ports 19451-19459. No USB, no /var/lib/psud,
without a running service. psud in "hardware" mode without a PSU serves
only to check migration, backfill, API and retention on a database from
an "older version" (as during a real upgrade). The data is
synthetic; this is NOT a hardware test.
"""
import csv
import io
import json
import os
import random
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
REF_12 = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 and sys.argv[2] else None
REF_14 = os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 and sys.argv[3] else None
PORT = 19451

FIELDS = ["total_power_w", "efficiency_percent", "temperature_c", "voltage_12v",
          "current_12v", "voltage_5v", "current_5v", "voltage_3v3", "current_3v3",
          "fan_rpm"]
HARD_FLAGS = 11
WARNING_FLAG = 4
STEP = 10                      # spacing of samples in the "legacy" database [s]
DAYS = 3

STATE = {}


def psuctl(*args, port=PORT, check_exit=None, timeout=120):
    env = dict(os.environ)
    env["TZ"] = "UTC"
    result = subprocess.run([PSUCTL, "--port", str(port)] + list(args),
                            capture_output=True, env=env, timeout=timeout)
    if check_exit is not None:
        T.check(result.returncode == check_exit,
                "psuctl %s: exit %d (expected %d)\n%s\n%s" % (
                    " ".join(args), result.returncode, check_exit,
                    result.stdout.decode(errors="replace")[-2000:],
                    result.stderr.decode(errors="replace")[-2000:]))
    return result


def wait_for(predicate, timeout, what):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        last = predicate()
        if last:
            return last
        time.sleep(0.2)
    raise T.Failure("timeout: %s (last=%r)" % (what, last))


def legacy_database(path, end_utc, gaps=()):
    """Database in the old schema (user_version 2) with data every STEP s.

    The schema is created by psud 1.4.0 when available; otherwise
    the new psud cannot be used (it would migrate to v3 at once), so the test
    is skipped.
    """
    creator = REF_14
    if creator is None:
        raise T.Skipped("psud 1.4.0 missing, cannot create the legacy database")
    with T.Psud(creator, PORT + 8, database=path).wait_ready():
        pass
    connection = sqlite3.connect(path)
    version = connection.execute("PRAGMA user_version").fetchone()[0]
    T.check(version == 2, "legacy schema version %d" % version)
    rng = random.Random(20261213)
    start = end_utc - DAYS * 86400
    rows = []
    timestamp = start
    index = 0
    while timestamp <= end_utc:
        if not any(low <= timestamp < high for low, high in gaps):
            quality = 0
            if index % 97 == 0:
                quality = 1          # twarda flaga
            elif index % 89 == 0:
                quality = WARNING_FLAG
            power = 150.0 + rng.uniform(-40, 400)
            fan = 0.0 if index % 13 == 0 else 600.0 + rng.uniform(0, 900)
            rows.append((timestamp, power, 88.0 + rng.uniform(0, 6),
                         30.0 + rng.uniform(0, 20), 12.0 + rng.uniform(-0.1, 0.1),
                         power / 12.0, 5.0 + rng.uniform(-0.05, 0.05), 3.0,
                         3.3 + rng.uniform(-0.03, 0.03), 2.0, fan, quality))
        timestamp += STEP
        index += 1
    connection.executemany(
        "INSERT INTO telemetry(timestamp_utc,total_power_w,efficiency_percent,"
        "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,voltage_3v3,"
        "current_3v3,fan_rpm,quality) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", rows)
    connection.execute(
        "INSERT INTO energy_minute(minute_start_utc,reported_energy_wh,"
        "estimated_input_energy_wh,reported_coverage_seconds,input_coverage_seconds,"
        "segment_count,updated_at_utc) VALUES(?,?,?,?,?,?,?)",
        (start - start % 60, 12.5, 13.9, 60.0, 60.0, 1, start))
    connection.commit()
    connection.close()
    return len(rows)


def python_aggregates(path, bucket):
    """Independent min/avg/max computation in Python (not SQL GROUP BY)."""
    connection = sqlite3.connect("file:%s?mode=ro" % path, uri=True)
    rows = connection.execute(
        "SELECT timestamp_utc,quality,%s FROM telemetry" % ",".join(FIELDS)).fetchall()
    connection.close()
    result = {}
    for row in rows:
        start = row[0] - row[0] % bucket
        entry = result.setdefault(start, {"n": 0, "flagged": 0, "warn": 0,
                                          "values": {f: [] for f in FIELDS}})
        entry["n"] += 1
        if row[1] & HARD_FLAGS:
            entry["flagged"] += 1
            continue
        if row[1] & WARNING_FLAG:
            entry["warn"] += 1
        for name, value in zip(FIELDS, row[2:]):
            if value is not None:
                entry["values"][name].append(value)
    return result


def close(a, b, relative=1e-6):
    if a is None or b is None:
        return a is None and b is None
    return abs(a - b) <= relative * max(1.0, abs(a), abs(b))


def close6(a, b):
    """The API and export give numbers with 6 significant digits (like /history)."""
    return close(a, b, 1e-5)


def storage(port=PORT, query=""):
    return T.get_json(port, "/api/v1/storage" + query, timeout=10)


def prepared():
    """Legacy database migrated and aggregated by the new psud (once per module)."""
    if "db" in STATE:
        return STATE
    tmp = tempfile.mkdtemp(prefix="psud-f2-")
    path = os.path.join(tmp, "legacy.db")
    end = int(time.time()) - 120
    end -= end % 60
    count = legacy_database(path, end)
    original = shutil.copy(path, os.path.join(tmp, "legacy-original.db"))
    daemon = T.Psud(PSUD, PORT, database=path).wait_ready()
    try:
        status = wait_for(lambda: storage()["aggregates"]["complete"] and storage(),
                          120, "backfill complete")
        log = daemon.read_log()
    finally:
        daemon.stop()
    STATE.update(db=path, original=original, tmp=tmp, count=count, end=end,
                 storage=status, log=log)
    return STATE


def test_migration_and_backfill_match_python():
    s = prepared()
    connection = sqlite3.connect(s["db"])
    version = connection.execute("PRAGMA user_version").fetchone()[0]
    total = connection.execute("SELECT COUNT(*) FROM telemetry").fetchone()[0]
    upto = connection.execute(
        "SELECT value FROM psud_meta WHERE key='agg_upto_id'").fetchone()[0]
    max_id = connection.execute("SELECT MAX(id) FROM telemetry").fetchone()[0]
    energy = connection.execute("SELECT COUNT(*) FROM energy_minute").fetchone()[0]
    vacuum = connection.execute("PRAGMA auto_vacuum").fetchone()[0]
    T.check(version == 5, "user_version %d" % version)  # F8: schemat 5
    T.check(total == s["count"], "telemetry rows changed: %d != %d" % (total, s["count"]))
    T.check(int(upto) == max_id, "watermark %s != max id %d" % (upto, max_id))
    T.check(energy >= 1, "energy_minute lost")
    T.check(vacuum == 0, "auto_vacuum changed on existing DB: %d" % vacuum)
    T.check("aggregates: building" in s["log"] and "aggregates: up to date" in s["log"],
            "missing backfill log lines:\n" + s["log"][-2000:])
    for table, bucket in (("agg_minute", 60), ("agg_hour", 3600)):
        expected = python_aggregates(s["db"], bucket)
        columns = ["bucket_start_utc", "sample_count", "flagged_count", "warning_count"]
        for name in FIELDS:
            columns += ["%s_min" % name, "%s_sum" % name, "%s_max" % name]
        rows = connection.execute("SELECT %s FROM %s" % (",".join(columns), table)).fetchall()
        T.check(len(rows) == len(expected), "%s: %d buckets, python %d" % (
            table, len(rows), len(expected)))
        for row in rows:
            entry = expected[row[0]]
            T.check((row[1], row[2], row[3]) == (entry["n"], entry["flagged"], entry["warn"]),
                    "%s %d counts %r vs %r" % (table, row[0], row[1:4], entry))
            for offset, name in enumerate(FIELDS):
                values = entry["values"][name]
                low, total_sum, high = row[4 + 3 * offset:7 + 3 * offset]
                if not values:
                    T.check(low is None and high is None, "%s %d %s" % (table, row[0], name))
                    continue
                T.check(close(low, min(values)) and close(high, max(values)) and
                        close(total_sum, sum(values)),
                        "%s %d %s: %r vs python %r/%r/%r" % (
                            table, row[0], name, (low, total_sum, high),
                            min(values), sum(values), max(values)))
    connection.close()


def test_aggregate_endpoint_matches_python():
    s = prepared()
    expected = python_aggregates(s["db"], 3600)
    with T.Psud(PSUD, PORT, database=s["db"]).wait_ready():
        data = T.get_json(PORT, "/api/v1/telemetry/aggregate?from=%d&to=%d&resolution=1h"
                          "&fields=total_power_w,fan_rpm" % (s["end"] - DAYS * 86400, s["end"]))
        auto = T.get_json(PORT, "/api/v1/telemetry/aggregate?from=%d&to=%d"
                          % (s["end"] - 30 * 86400, s["end"]))
        status, _, body, _ = T.http_get(PORT, "/api/v1/telemetry/aggregate?resolution=5m")
    T.check(status == 400, "bad resolution: %d %r" % (status, body[:200]))
    T.check(data["resolution"] == "1h" and data["aggregates_complete"] is True, data["resolution"])
    T.check(data["fields"] == ["total_power_w", "fan_rpm"], data["fields"])
    T.check(len(data["points"]) == len(expected) == data["count"], "%d vs %d" % (
        len(data["points"]), len(expected)))
    for point in data["points"]:
        entry = expected[point["t"]]
        T.check(point["samples"] == entry["n"] and point["flagged"] == entry["flagged"],
                point)
        for name in ("total_power_w", "fan_rpm"):
            values = entry["values"][name]
            low, avg, high = point[name]
            T.check(close6(low, min(values)) and close6(high, max(values)) and
                    close6(avg, sum(values) / len(values)),
                    "%d %s %r vs %r" % (point["t"], name, point[name],
                                        (min(values), sum(values) / len(values), max(values))))
    # The "auto" rule: 30 days -> minute aggregates with a bucket enlarged to <= 2000 points.
    T.check(auto["resolution"] == "1m" and auto["bucket_seconds"] % 60 == 0 and
            len(auto["points"]) <= 2000, (auto["resolution"], auto["bucket_seconds"]))


def test_export_csv_and_psuctl_match_sql():
    s = prepared()
    begin = s["end"] - 86400
    connection = sqlite3.connect("file:%s?mode=ro" % s["db"], uri=True)
    sql_rows = connection.execute(
        "SELECT timestamp_utc,total_power_w,quality FROM telemetry "
        "WHERE timestamp_utc BETWEEN ? AND ? ORDER BY timestamp_utc,id",
        (begin, s["end"])).fetchall()
    connection.close()
    tmp = s["tmp"]
    with T.Psud(PSUD, PORT, database=s["db"]).wait_ready():
        status, head, body, _ = T.http_get(
            PORT, "/api/v1/export?format=csv&from=%d&to=%d&resolution=raw" % (begin, s["end"]),
            timeout=30)
        T.check(status == 200 and "chunked" in head.lower(), head)
        out = os.path.join(tmp, "export.csv")
        psuctl("export", "--from", str(begin), "--to", str(s["end"]), "--output", out,
               check_exit=0)
        out_1m = os.path.join(tmp, "export-1m.csv")
        psuctl("export", "--from", str(begin), "--to", str(s["end"]), "--resolution", "1m",
               "--fields", "total_power_w", "--output", out_1m, check_exit=0)
        info = psuctl("storage", "--json", check_exit=0)
        text = psuctl("storage", check_exit=0)
    # Chunked decoding on the test side (independent of psuctl).
    decoded = b""
    rest = body
    while True:
        size_line, _, rest = rest.partition(b"\r\n")
        size = int(size_line, 16)
        if size == 0:
            break
        decoded += rest[:size]
        rest = rest[size + 2:]
    for content in (decoded.decode(), open(out).read()):
        records = list(csv.reader(io.StringIO(content)))
        T.check(records[0][0] == "timestamp_utc" and records[0][-1] == "quality", records[0])
        T.check(len(records) - 1 == len(sql_rows), "%d vs %d" % (len(records) - 1, len(sql_rows)))
        power = records[0].index("total_power_w")
        for record, row in zip(records[1:], sql_rows):
            T.check(int(record[0]) == row[0] and close6(float(record[power]), row[1]) and
                    int(record[-1]) == row[2], "%r vs %r" % (record, row))
    minute = list(csv.reader(open(out_1m)))
    T.check(minute[0][:6] == ["bucket_start_utc", "time_local", "bucket_seconds",
                              "sample_count", "flagged_count", "warning_count"], minute[0])
    T.check(minute[0][6:] == ["total_power_w_min", "total_power_w_avg", "total_power_w_max"],
            minute[0])
    T.check(1438 <= len(minute) - 1 <= 1442, "1m rows %d" % (len(minute) - 1))
    data = json.loads(info.stdout)
    T.check(data["database"]["schema_version"] == 5 and data["aggregates"]["complete"], data)
    T.check(data["retention"]["enabled"] is False, data["retention"])
    T.check("1 min aggregates" in text.stdout.decode(), text.stdout[:500])


def test_default_configuration_deletes_nothing():
    s = prepared()
    path = os.path.join(s["tmp"], "default.db")
    shutil.copy(s["db"], path)
    before = sqlite3.connect(path).execute("SELECT COUNT(*) FROM telemetry").fetchone()[0]
    with T.Psud(PSUD, PORT, database=path).wait_ready() as daemon:
        time.sleep(3)
        info = storage()
        log = daemon.read_log()
    after = sqlite3.connect(path).execute("SELECT COUNT(*) FROM telemetry").fetchone()[0]
    T.check(before == after, "rows deleted with default config: %d -> %d" % (before, after))
    T.check(info["retention"]["enabled"] is False and
            not any(info["retention"]["total_deleted"].values()) and
            info["retention"]["last_run_utc"] is None,
            info["retention"])
    T.check("retention: removed" not in log, log[-1500:])


def test_retention_deletes_exactly_preview():
    if REF_14 is None:
        raise T.Skipped("psud 1.4.0 missing, cannot create the legacy database")
    tmp = tempfile.mkdtemp(prefix="psud-f2-ret-")
    path = os.path.join(tmp, "ret.db")
    now = int(time.time())
    end = now - 120
    end -= end % 3600
    # Gaps of +-30 min around the retention limits: the seconds that pass between
    # the preview and the deletion do not change the row count.
    gaps = [(now - 86400 - 1800, now - 86400 + 1800),
            (now - 2 * 86400 - 1800, now - 2 * 86400 + 1800)]
    legacy_database(path, end, gaps)
    with T.Psud(PSUD, PORT + 1, database=path).wait_ready():
        wait_for(lambda: storage(PORT + 1)["aggregates"]["complete"], 120, "backfill")
        preview = json.loads(psuctl("retention", "preview", "--raw-days", "1",
                                    "--minute-days", "2", "--json", port=PORT + 1,
                                    check_exit=0).stdout)
    tables = preview["preview"]["tables"]
    connection = sqlite3.connect(path)
    counts = {name: connection.execute("SELECT COUNT(*) FROM %s" % name).fetchone()[0]
              for name in ("telemetry", "agg_minute", "agg_hour", "energy_minute")}
    connection.close()
    T.check(tables["telemetry"]["rows"] > 0 and tables["agg_minute"]["rows"] > 0, tables)
    T.check(tables["agg_hour"]["rows"] == 0, tables["agg_hour"])
    with T.Psud(PSUD, PORT + 1, database=path,
                extra=("--retention-raw-days", "1", "--retention-minute-days", "2")
                ).wait_ready() as daemon:
        info = wait_for(lambda: (lambda d: d if d["retention"]["last_run_utc"] and
                                 not d["retention"]["running"] else None)(storage(PORT + 1)),
                        120, "retention pass")
        log = daemon.read_log()
    connection = sqlite3.connect(path)
    after = {name: connection.execute("SELECT COUNT(*) FROM %s" % name).fetchone()[0]
             for name in counts}
    oldest = connection.execute("SELECT MIN(timestamp_utc) FROM telemetry").fetchone()[0]
    connection.close()
    for name in ("telemetry", "agg_minute", "agg_hour"):
        T.check(counts[name] - after[name] == tables[name]["rows"],
                "%s: deleted %d, preview %d" % (name, counts[name] - after[name],
                                                 tables[name]["rows"]))
    T.check(after["energy_minute"] == counts["energy_minute"], "energy touched by retention")
    T.check(oldest >= now - 86400, "raw older than 1 day left: %d" % oldest)
    T.check(info["retention"]["enabled"] and info["retention"]["raw_days"] == 1, info["retention"])
    T.check("retention: removed" in log, log[-1500:])


def test_old_daemons_read_migrated_database():
    s = prepared()
    tested = 0
    for name, binary, legacy in (("1.2.0", REF_12, True), ("1.4.0", REF_14, False)):
        if binary is None:
            continue
        copy = os.path.join(s["tmp"], "old-%s.db" % name)
        shutil.copy(s["db"], copy)
        with T.Psud(binary, PORT + 2, database=copy, legacy=legacy).wait_ready() as old:
            history = T.get_json(PORT + 2, "/api/v1/telemetry/history?limit=50")
            total = T.get_json(PORT + 2, "/api/v1/energy/total")
        T.check(len(history["telemetry"]) == 50, "psud %s history" % name)
        T.check("energy" in total, "psud %s energy" % name)
        T.check(old.process.returncode == 0, "psud %s exit %r" % (name, old.process.returncode))
        connection = sqlite3.connect(copy)
        version = connection.execute("PRAGMA user_version").fetchone()[0]
        minute = connection.execute("SELECT COUNT(*) FROM agg_minute").fetchone()[0]
        connection.close()
        T.check(version == 5, "psud %s changed user_version to %d" % (name, version))
        T.check(minute > 0, "psud %s dropped aggregates" % name)
        tested += 1
    if tested == 0:
        raise T.Skipped("missing REF_PSUD 1.2.0 / 1.4.0")


def test_simulator_live_aggregation_and_final_flush():
    scenario = os.path.join(T.SYNTHETIC, "idle.txt")
    with T.Psud(PSUD, PORT + 3, scenario, sample_ms=100).wait_ready() as daemon:
        time.sleep(2.5)
    T.check(daemon.process.returncode == 0, "exit %r" % daemon.process.returncode)
    rows = daemon.query("SELECT COUNT(*), MAX(id) FROM telemetry")[0]
    minute = daemon.query("SELECT SUM(sample_count) FROM agg_minute")[0][0]
    hour = daemon.query("SELECT SUM(sample_count) FROM agg_hour")[0][0]
    upto = daemon.query("SELECT value FROM psud_meta WHERE key='agg_upto_id'")[0][0]
    T.check(rows[0] > 5, "too few samples %d" % rows[0])
    T.check(minute == rows[0] == hour, "agg %r/%r vs telemetry %d" % (minute, hour, rows[0]))
    T.check(int(upto) == rows[1], "watermark %s vs %d" % (upto, rows[1]))


def test_slow_export_client_does_not_block_api():
    s = prepared()
    with T.Psud(PSUD, PORT + 4, database=s["db"]).wait_ready():
        slow = socket.create_connection(("127.0.0.1", PORT + 4), timeout=5)
        slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        slow.sendall(("GET /api/v1/export?format=json&resolution=raw&from=%d&to=%d HTTP/1.1\r\n"
                      "Host: 127.0.0.1\r\nConnection: close\r\n\r\n"
                      % (s["end"] - DAYS * 86400, s["end"])).encode())
        slow.recv(1024)          # read only the beginning and "fall asleep"
        worst = 0.0
        for _ in range(20):
            status, _, _, elapsed = T.http_get(PORT + 4, "/api/v1/health", timeout=5)
            T.check(status in (200, 503), "health %d" % status)
            worst = max(worst, elapsed)
        latest = T.get_json(PORT + 4, "/api/v1/telemetry/aggregate?resolution=1h")
        slow.close()
    T.check(worst < 1.0, "API blocked by slow export: %.3f s" % worst)
    T.check("points" in latest, latest)


if __name__ == "__main__":
    for binary in (PSUD, PSUCTL):
        if not os.access(binary, os.X_OK):
            print("missing %s" % binary)
            sys.exit(1)
    code = T.run([
        test_migration_and_backfill_match_python,
        test_aggregate_endpoint_matches_python,
        test_export_csv_and_psuctl_match_sql,
        test_default_configuration_deletes_nothing,
        test_retention_deletes_exactly_preview,
        test_old_daemons_read_migrated_database,
        test_simulator_live_aggregation_and_final_flush,
        test_slow_export_client_does_not_block_api,
    ])
    if "tmp" in STATE:
        shutil.rmtree(STATE["tmp"], ignore_errors=True)
    sys.exit(code)
