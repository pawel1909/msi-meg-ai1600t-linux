#!/usr/bin/env python3
"""Demo database for GUI screenshots (SYNTHETIC data).

    make-demo-db.py PSUD BAZA [DNI]

psud creates the schema (a short start in simulator mode, so the database
has data_source=simulated and --simulate can keep using it).
Then the script adds history: DAYS days every 10 s (default 30), the last
6 h every 1 s, two data gaps, a set of finished events of all types
and a few finished measurement sessions. psud builds the 1 min / 1 h aggregates at the next start.
"""
import math
import os
import random
import sqlite3
import subprocess
import sys
import time


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    psud, path = sys.argv[1], sys.argv[2]
    days = int(sys.argv[3]) if len(sys.argv) > 3 else 30
    if os.path.exists(path):
        sys.exit("database already exists: %s" % path)
    here = os.path.dirname(os.path.abspath(__file__))
    scenario = os.path.join(here, "demo-scenario.txt")
    process = subprocess.Popen([psud, "--database", path, "--port", "19399",
                                "--simulate", scenario, "--flush-seconds", "30"],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1.5)
    process.terminate()
    process.wait(timeout=10)

    now = int(time.time()) - 5
    start = now - days * 86400
    dense_from = now - 6 * 3600
    gaps = [(now - 3 * 86400, now - 3 * 86400 + 5400),   # 1.5 h without data
            (now - 2 * 3600, now - 2 * 3600 + 600)]       # 10 min without data
    rng = random.Random(20261213)
    rows = []
    level = 300.0
    t = start
    while t < now - 60:
        step = 1 if t >= dense_from else 10
        if not any(a <= t < b for a, b in gaps):
            if t % 900 < step:
                hour = (t // 3600) % 24
                base = [90.0, 180.0, 320.0, 650.0, 1050.0]
                weights = [4, 3, 3, 2, 1] if 8 <= hour <= 23 else [8, 2, 1, 0, 0]
                level = rng.choices(base, weights)[0]
            daily = 1.0 + 0.15 * math.sin(2 * math.pi * (t % 86400) / 86400)
            power = max(40.0, level * daily + rng.uniform(-15, 15))
            temp = 30.0 + power / 45.0 + rng.uniform(-0.6, 0.6)
            eff = 84.0 + 8.5 * min(power, 900.0) / 900.0 + rng.uniform(-0.3, 0.3)
            v12 = 12.08 - power / 40000.0 + rng.uniform(-0.02, 0.02)
            fan = 0.0 if power < 300 else 450.0 + power / 2.5
            quality = 0
            if rng.random() < 0.0004:
                quality, power = 1 | (1 << 8), 5000.0
            rows.append((t, power, eff, temp, v12, power / 12.0,
                         5.02 + rng.uniform(-0.02, 0.02), 1.5 + rng.uniform(0, 0.4),
                         3.31 + rng.uniform(-0.01, 0.01), 1.0 + rng.uniform(0, 0.3),
                         fan, quality))
        t += step
    connection = sqlite3.connect(path)
    connection.executemany(
        "INSERT INTO telemetry(timestamp_utc,total_power_w,efficiency_percent,"
        "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,voltage_3v3,"
        "current_3v3,fan_rpm,quality) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", rows)
    events = [
        (now - 20 * 86400, now - 20 * 86400 + 840, "threshold", "temperature_high", "temperature_c",
         "warning", 74.6, 70.0, 1, "Threshold exceeded: temperature_c above 70 C (warning) for at least 10 s; peak 74.6 C"),
        (now - 9 * 86400, now - 9 * 86400 + 300, "threshold", "temperature_high", "temperature_c",
         "critical", 87.1, 85.0, 2, "Threshold exceeded: temperature_c above 85 C (critical) for at least 10 s; peak 87.1 C"),
        (now - 6 * 86400, now - 6 * 86400 + 12, "statistical", "voltage_12v_jump", "voltage_12v",
         "info", 11.71, 12.05, 1, "Unusual change: voltage_12v 11.71 V vs median 12.05 V"),
        (gaps[0][0], gaps[0][0] + 35, "communication", "communication", None,
         "warning", 4.0, None, 1, "PSU communication failed: USB transfer timed out (4 attempts)"),
        (gaps[0][0], gaps[0][1], "no_data", "no_data", None,
         "warning", 5400.0, None, 1, "No data for 5400 s"),
        (gaps[1][0], gaps[1][1], "no_data", "no_data", None,
         "warning", 600.0, None, 1, "No data for 600 s"),
        (now - 26 * 3600, now - 26 * 3600 + 20, "invalid_reading", "invalid_reading", "total_power_w",
         "warning", 3.0, None, 1, "Rejected readings: 3 samples with hard quality flag"),
        (now - 25 * 3600, now - 25 * 3600 + 1800, "threshold", "power_high", "total_power_w",
         "warning", 1612.0, 1600.0, 1, "Threshold exceeded: total_power_w above 1600 W (warning) for at least 5 s; peak 1612 W"),
        (gaps[1][1] + 1, gaps[1][1] + 1, "service", "service_start", None,
         "info", None, None, 1, "psud 1.7.0 started (sampling 1000 ms, default rules)"),
    ]
    connection.executemany(
        "INSERT INTO events(start_utc,end_utc,type,rule,parameter,level,value,threshold,"
        "occurrences,description,updated_utc) VALUES(?,?,?,?,?,?,?,?,?,?,?)",
        [e + (e[1],) for e in events])
    sessions = [
        ("high_load", "Render 4K", "", now - 10 * 86400, now - 10 * 86400 + 3600),
        ("render", "Blender – test scene", "custom profile", now - 4 * 86400, now - 4 * 86400 + 5400),
        ("idle", "Desktop", "", now - 2 * 86400, now - 2 * 86400 + 7200),
        ("benchmark", "GPU benchmark", "3 runs", now - 5 * 3600, now - 5 * 3600 + 1200),
        ("gaming", "Evening game", "", now - 3 * 3600 - 1800, now - 3 * 3600 + 900),
    ]
    has_sessions = connection.execute(
        "SELECT count(*) FROM sqlite_master WHERE type='table' AND name='sessions'").fetchone()[0]
    if has_sessions:
        connection.executemany(
            "INSERT INTO sessions(profile,name,note,start_utc,stop_utc,source,start_client,"
            "stop_client,updated_utc) VALUES(?,?,?,?,?,'simulated','demo','demo',?)",
            [s + (s[4],) for s in sessions])
    connection.commit()
    connection.close()
    print("demo database: %s (%d samples, %d events, %d sessions)"
          % (path, len(rows), len(events), len(sessions) if has_sessions else 0))


if __name__ == "__main__":
    main()
