"""Events and anomalies on a running psud (simulator).

Usage: python3 -I test_events.py BUILD_DIR [REF_PSUD_16]

Temporary databases, test ports 19470-19479. No USB, no /var/lib/psud,
without a running service. Replay scenarios (synthetic data, NOT a hardware
test):
  - a 30 s disconnect -> exactly one communication and one no_data event;
  - 5 s above the temperature threshold and 5 bad frames -> one threshold
    (with a start and an end) and one invalid_reading;
  - a rules file with an error -> psud starts on the default rules with a
    readable message; psuctl rules check returns an error with a line number;
  - stop, restart and interruption (SIGKILL) -> service events,
    closing of active events, data gap;
  - psuctl events / events summary;
  - optional REF_PSUD_16 (psud 1.6.0): the old version reads a v4 database.
"""
import os
import shutil
import signal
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
REF_16 = sys.argv[2] if len(sys.argv) > 2 and sys.argv[2] else None
PORT = 19470
TMP = tempfile.mkdtemp(prefix="psud-events-")


def write_rules(name, text):
    path = os.path.join(TMP, name)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write(text)
    return path


def events(database, where="1"):
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        connection.row_factory = sqlite3.Row
        return [dict(row) for row in connection.execute(
            "SELECT * FROM events WHERE %s ORDER BY id" % where)]
    finally:
        connection.close()


def by_type(rows, kind):
    return [row for row in rows if row["type"] == kind]


def psuctl(*args, port=PORT, expect=0):
    result = subprocess.run([PSUCTL, "--port", str(port)] + list(args),
                            capture_output=True, text=True, timeout=30)
    T.check(result.returncode == expect,
            "psuctl %s: exit %d (expected %d)\n%s\n%s" % (
                " ".join(args), result.returncode, expect, result.stdout, result.stderr))
    return result.stdout


def wait_for(predicate, timeout, message):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.25)
    raise T.Failure(message)


def test_disconnect_30s_one_event_each():
    scenario = os.path.join(T.SYNTHETIC, "events-disconnect-30s.txt")
    rules = write_rules("none.conf", "")
    with T.Psud(PSUD, PORT, scenario=scenario, extra=["--rules", rules]).wait_ready() as psud:
        # Reconnects after 1, 2, 4, 8, 16 s: data returns about 31 s after the disconnect.
        def recovered():
            rows = T.get_json(PORT, "/api/v1/events?type=communication,no_data")["events"]
            return rows if len(rows) == 2 and not any(r["active"] for r in rows) else None
        rows = wait_for(recovered, 60, "no closed communication/no_data pair:\n" +
                        psud.read_log())
        summary = T.get_json(PORT, "/api/v1/events/summary")
        database = psud.database
    stored = events(database)
    comm = by_type(stored, "communication")
    gap = by_type(stored, "no_data")
    T.check(len(comm) == 1 and len(gap) == 1, "expected one of each: %r" % stored)
    T.check(not by_type(stored, "threshold") and not by_type(stored, "invalid_reading"),
            "unexpected events: %r" % stored)
    T.check(comm[0]["level"] == "warning" and gap[0]["level"] == "warning", stored)
    duration = gap[0]["end_utc"] - gap[0]["start_utc"]
    T.check(29 <= duration <= 36, "no_data duration %d s" % duration)
    T.check(comm[0]["value"] >= 2, "communication attempts %r" % comm[0]["value"])
    T.check(gap[0]["start_utc"] <= comm[0]["start_utc"] <= gap[0]["start_utc"] + 2,
            "communication should start with the gap: %r" % stored)
    T.check(summary["by_type"]["communication"] == 1 and summary["by_type"]["no_data"] == 1,
            summary)
    T.check(summary["rules"]["source"] == "file" and summary["rules"]["error"] is None,
            summary["rules"])
    services = [row["rule"] for row in by_type(stored, "service")]
    T.check(services == ["service_start", "service_stop"], services)
    T.check(all(row["end_utc"] is not None for row in stored), "active rows left: %r" % stored)
    T.check(len(rows) == 2, rows)


def test_threshold_and_invalid_reading():
    scenario = os.path.join(T.SYNTHETIC, "events-threshold.txt")
    rules = write_rules("fast.conf", "[threshold temperature_high]\nmin_duration = 1\n"
                        "[invalid_reading]\nclear_after = 2\n")
    with T.Psud(PSUD, PORT + 1, scenario=scenario, extra=["--rules", rules]).wait_ready() as psud:
        def settled():
            rows = T.get_json(PORT + 1, "/api/v1/events?type=threshold,invalid_reading")["events"]
            return rows if len(rows) == 2 and not any(r["active"] for r in rows) else None
        rows = wait_for(settled, 40, "threshold/invalid_reading not settled:\n" + psud.read_log())
        # Nothing new appears once the scenario is over.
        time.sleep(2)
        listing = psuctl("events", port=PORT + 1)
        summary_text = psuctl("events", "summary", port=PORT + 1)
        as_json = psuctl("events", "--type", "threshold", "--json", port=PORT + 1)
        database = psud.database
    stored = events(database)
    threshold = by_type(stored, "threshold")
    invalid = by_type(stored, "invalid_reading")
    T.check(len(threshold) == 1 and len(invalid) == 1, "events: %r" % stored)
    T.check(threshold[0]["rule"] == "temperature_high" and threshold[0]["level"] == "warning",
            threshold)
    T.check(threshold[0]["value"] == 80 and threshold[0]["threshold"] == 70, threshold)
    T.check(4 <= threshold[0]["end_utc"] - threshold[0]["start_utc"] <= 7,
            "threshold duration: %r" % threshold)
    T.check(invalid[0]["value"] == 5 and "total_power_w" in invalid[0]["description"], invalid)
    T.check(not [r for r in stored if r["rule"] == "power_high"], "power_high on bad frames")
    T.check(len([r for r in stored if r["type"] not in ("service",)]) == 2, stored)
    T.check("temperature_high" in listing and "WARNING" in listing, listing)
    T.check("thresholds 1" in summary_text and "reading anomalies 1" in summary_text, summary_text)
    T.check('"rule":"temperature_high"' in as_json and '"invalid_reading"' not in as_json,
            as_json)
    T.check(len(rows) == 2, rows)


def test_invalid_rules_file_falls_back_to_defaults():
    bad = write_rules("bad.conf", "[threshold temperature_high]\nwarning = 70\n"
                      "warnign = 60\n")
    good = write_rules("good.conf", "[threshold temperature_high]\nwarning = 65\n")
    out = subprocess.run([PSUCTL, "rules", "check", bad], capture_output=True, text=True)
    T.check(out.returncode == 2 and "line 3: unknown key 'warnign'" in out.stdout,
            "rules check bad: %d %s" % (out.returncode, out.stdout))
    out = subprocess.run([PSUCTL, "rules", "check", good], capture_output=True, text=True)
    T.check(out.returncode == 0 and "OK:" in out.stdout and "warn. 65" in out.stdout,
            "rules check good: %d %s" % (out.returncode, out.stdout))
    out = subprocess.run([PSUCTL, "rules", "check", os.path.join(TMP, "missing.conf")],
                         capture_output=True, text=True)
    T.check(out.returncode == 0 and "No file" in out.stdout, out.stdout)
    scenario = os.path.join(T.SYNTHETIC, "idle.txt")
    with T.Psud(PSUD, PORT + 2, scenario=scenario, extra=["--rules", bad]).wait_ready() as psud:
        rules = T.get_json(PORT + 2, "/api/v1/events/rules")
        report = T.get_json(PORT + 2, "/api/v1/diagnostics")
        log = psud.read_log()
    T.check(rules["state"]["source"] == "defaults_after_error", rules["state"])
    T.check("line 3: unknown key 'warnign'" in rules["state"]["error"], rules["state"])
    T.check(rules["state"]["detection"] is True, rules["state"])
    T.check(rules["threshold"][0]["warning"] == 70, "defaults expected: %r" % rules["threshold"][0])
    T.check("invalid rules file" in log and "line 3" in log and "psuctl rules check" in log,
            "log message:\n" + log)
    check = [c for c in report["checks"] if c["id"] == "events.rules"]
    T.check(check and check[0]["level"] == "WARNING", check)
    # A rules file with an error does not stop the daemon.
    T.check(psud.process.returncode == 0, "exit %r" % psud.process.returncode)


def test_restart_and_unclean_stop():
    scenario = os.path.join(T.SYNTHETIC, "idle.txt")
    rules = write_rules("restart.conf", "[threshold temperature_high]\nwarning = 30\n"
                        "min_duration = 1\n")
    database = os.path.join(TMP, "restart.db")
    # idle.txt: T=35 > 30 -> threshold exceeded all the time.
    with T.Psud(PSUD, PORT + 3, scenario=scenario, database=database,
                extra=["--rules", rules], flush_seconds=30).wait_ready():
        wait_for(lambda: T.get_json(PORT + 3, "/api/v1/events?active=1")["events"], 10,
                 "no active threshold event")
    stored = events(database)
    T.check([r["rule"] for r in by_type(stored, "service")] == ["service_start", "service_stop"],
            stored)
    T.check(all(r["end_utc"] is not None for r in stored), "active after stop: %r" % stored)
    T.check("[ended by psud stop]" in by_type(stored, "threshold")[0]["description"], stored)

    # A second start after a clean stop: no service_unclean_stop.
    psud = T.Psud(PSUD, PORT + 3, scenario=scenario, database=database,
                  extra=["--rules", rules], flush_seconds=30).wait_ready()
    wait_for(lambda: T.get_json(PORT + 3, "/api/v1/events?active=1")["events"], 10,
             "no active threshold event after restart")
    time.sleep(1.5)
    # Interrupted without a stop (crash/power loss).
    psud.process.send_signal(signal.SIGKILL)
    psud.process.wait()
    psud.log.close()
    time.sleep(4)   # data gap > 3 s
    with T.Psud(PSUD, PORT + 3, scenario=scenario, database=database,
                extra=["--rules", rules], flush_seconds=30).wait_ready() as third:
        summary = T.get_json(PORT + 3, "/api/v1/events/summary?from=0")
        log = third.read_log()
    stored = events(database)
    services = [r["rule"] for r in by_type(stored, "service")]
    T.check(services == ["service_start", "service_stop", "service_start",
                         "service_unclean_stop", "service_start", "service_stop"],
            "service sequence %r" % services)
    unclean = [r for r in stored if r["rule"] == "service_unclean_stop"][0]
    T.check(unclean["level"] == "warning", unclean)
    gaps = [r for r in by_type(stored, "no_data") if r["level"] == "info"]
    # The gap after SIGKILL (> 4 s) is an event; an immediate restart after
    # a clean stop (< 3 s) is not.
    T.check(len(gaps) >= 1 and all("not running" in g["description"] for g in gaps),
            "offline gaps: %r" % gaps)
    T.check(any(g["end_utc"] - g["start_utc"] >= 4 for g in gaps), gaps)
    left = [r for r in stored if "[ended: psud was not running]" in r["description"]]
    T.check(len(left) == 1 and left[0]["type"] == "threshold", "stale events: %r" % left)
    T.check(left[0]["end_utc"] >= left[0]["start_utc"], left)
    T.check("closed 1 event(s) left active" in log, log)
    T.check(all(r["end_utc"] is not None for r in stored), "active rows left: %r" % stored)
    T.check(summary["by_type"]["service"] >= 5, summary["by_type"])


def test_old_daemon_reads_v4_database():
    if REF_16 is None:
        raise T.Skipped("missing REF_PSUD_16 (psud 1.6.0)")
    database = os.path.join(TMP, "restart.db")
    if not os.path.exists(database):
        raise T.Skipped("missing database from test_restart_and_unclean_stop")
    copy = os.path.join(TMP, "old-1.6.db")
    shutil.copy(database, copy)
    before = events(copy)
    scenario = os.path.join(T.SYNTHETIC, "idle.txt")
    with T.Psud(REF_16, PORT + 4, scenario=scenario, database=copy).wait_ready() as old:
        history = T.get_json(PORT + 4, "/api/v1/telemetry/history?limit=10")
        status, _, _, _ = T.http_get(PORT + 4, "/api/v1/events")
    T.check(len(history["telemetry"]) > 0, history)
    T.check(status == 404, "psud 1.6.0 has no /events: %d" % status)
    T.check(old.process.returncode == 0, "exit %r" % old.process.returncode)
    connection = sqlite3.connect(copy)
    version = connection.execute("PRAGMA user_version").fetchone()[0]
    connection.close()
    T.check(version == 5, "psud 1.6.0 changed user_version to %d" % version)
    T.check(events(copy) == before, "psud 1.6.0 modified events")


if __name__ == "__main__":
    for binary in (PSUD, PSUCTL):
        if not os.access(binary, os.X_OK):
            print("missing %s" % binary)
            sys.exit(1)
    try:
        status = T.run([test_disconnect_30s_one_event_each, test_threshold_and_invalid_reading,
                        test_invalid_rules_file_falls_back_to_defaults,
                        test_restart_and_unclean_stop, test_old_daemon_reads_v4_database])
    finally:
        shutil.rmtree(TMP, ignore_errors=True)
    sys.exit(status)
