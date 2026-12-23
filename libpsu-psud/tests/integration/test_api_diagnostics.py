"""/health, /version, /diagnostics, Host check, psuctl.

Usage: python3 -I test_api_diagnostics.py BUILD_DIR

Everything runs on the simulator (psud --simulate) and temporary databases; port 19431.
No USB, no /var/lib/psud and no running service.
"""
import html.parser
import json
import os
import random
import socket
import sqlite3
import stat
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import psudtest as T  # noqa: E402

BUILD = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build")
PSUD = os.path.join(BUILD, "psud")
PSUCTL = os.path.join(BUILD, "psuctl")
PORT = 19431


def scenario(name):
    return os.path.join(T.SYNTHETIC, name)


def psuctl(*args, env=None, port=PORT, check_exit=None):
    full_env = dict(os.environ)
    full_env["TZ"] = "UTC"
    if env:
        full_env.update(env)
    result = subprocess.run([PSUCTL, "--port", str(port)] + list(args),
                            capture_output=True, env=full_env, timeout=120)
    if check_exit is not None:
        T.check(result.returncode == check_exit,
                "psuctl %s: exit %d (expected %d)\nstdout:\n%s\nstderr:\n%s" % (
                    " ".join(args), result.returncode, check_exit,
                    result.stdout.decode(errors="replace")[-3000:],
                    result.stderr.decode(errors="replace")[-2000:]))
    return result


def fake_install_root():
    """A fake installation for the client-side checks (PSUCTL_ROOT)."""
    root = tempfile.mkdtemp(prefix="psuctl-root-")
    files = {
        "usr/lib/libpsu.so.1": "",
        "usr/lib/libpsu.so.1.4.0": "",
        "usr/lib/systemd/system/psud.service": "[Service]\n",
        "usr/lib/sysusers.d/psud.conf": "u psud - - /var/lib/psud\n",
        "usr/lib/udev/rules.d/99-msi-psu.rules":
            'SUBSYSTEM=="usb", ATTR{idVendor}=="0db0", ATTR{idProduct}=="c9eb", '
            'MODE="0660", GROUP="psud"\n',
        "etc/psud.conf": 'PSUD_OPTIONS="--database /var/lib/psud/telemetry.db '
                         '--sample-ms 1000 --flush-seconds 60 --listen 127.0.0.1 '
                         '--port 9187"\n',
        "usr/share/applications/io.github.pawel.msipsumonitor.desktop": "[Desktop Entry]\n",
        "usr/share/plasma/plasmoids/io.github.pawel.msipsumonitor.power/metadata.json":
            '{"KPlugin": {"Id": "io.github.pawel.msipsumonitor.power", "Version": "1.0.4"}}',
    }
    for relative, content in files.items():
        path = os.path.join(root, relative)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as handle:
            handle.write(content)
    bin_dir = os.path.join(root, "usr", "bin")
    os.makedirs(bin_dir, exist_ok=True)
    gui = os.path.join(bin_dir, "msipsumonitor")
    with open(gui, "w") as handle:
        handle.write("#!/bin/sh\nexit 0\n")
    os.chmod(gui, 0o755)
    os.symlink(PSUD, os.path.join(bin_dir, "psud"))
    tools = os.path.join(root, "fake-tools")
    os.makedirs(tools)
    systemctl = os.path.join(tools, "systemctl")
    with open(systemctl, "w") as handle:
        handle.write('#!/bin/sh\ncase "$1" in\n'
                     '  is-active) echo active ;;\n'
                     '  is-enabled) echo enabled ;;\n'
                     '  restart) echo "$@" >> "$(dirname "$0")/restart.log" ;;\n'
                     'esac\nexit 0\n')
    os.chmod(systemctl, 0o755)
    xdg = os.path.join(tools, "xdg-mime")
    with open(xdg, "w") as handle:
        handle.write("#!/bin/sh\necho io.github.pawel.msipsumonitor.desktop\n")
    os.chmod(xdg, 0o755)
    env = {"PSUCTL_ROOT": root, "PSUCTL_SYSTEMCTL": systemctl,
           "PSUCTL_XDG_MIME": xdg, "HOME": os.path.join(root, "home")}
    return root, env


def wait_for(predicate, timeout, message):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.1)
    raise T.Failure(message)


# --------------------------------------------------------------------------


def test_health_ok_version_and_age():
    with T.Psud(PSUD, PORT, scenario("idle.txt")).wait_ready() as d:
        health = wait_for(lambda: (lambda h: h if h["status"] == "ok" else None)(
            T.get_json(PORT, "/api/v1/health")), 5, "health never ok")
        T.check(health["source"] == "simulated", health)
        T.check(health["connected"] is True, health)
        T.check(health["last_sample"]["age_seconds"] <= 2, health)
        T.check(health["database"]["api_connection"] == "open", health)
        T.check(health["database"]["schema_version"] == 5, health)
        T.check(health["counters"]["reads_ok"] > 0, health)
        T.check(health["last_error"] is None, health)
        version = T.get_json(PORT, "/api/v1/version")
        T.check(version["api"]["revision"] >= 6, version)
        T.check(version["daemon"] == version["libpsu"], version)
        latest = T.get_json(PORT, "/api/v1/telemetry/latest")
        T.check(isinstance(latest["age_seconds"], int) and latest["age_seconds"] <= 2, latest)
        T.check(list(latest.keys()) == ["connected", "telemetry", "source", "age_seconds"],
                "field order changed: %s" % list(latest.keys()))
        out = subprocess.run([PSUD, "--version"], capture_output=True, timeout=10)
        T.check(out.returncode == 0 and out.stdout.decode().startswith(
            "psud %s " % version["daemon"]), out)


def test_health_disconnected_and_reconnect():
    with T.Psud(PSUD, PORT, scenario("disconnect-10s.txt")).wait_ready() as d:
        # Before the first sample the state is also "disconnected"; wait for
        # a disconnect after successful reads.
        health = wait_for(lambda: (lambda h: h if h["status"] == "disconnected" and
                                   h["counters"]["reads_ok"] > 0 else None)(
            T.get_json(PORT, "/api/v1/health")), 12, "never disconnected")
        T.check(health["connected"] is False, health)
        T.check(health["last_error"]["name"] == "PSU_ERR_DISCONNECTED" or
                health["last_error"]["name"] == "PSU_ERR_NOT_FOUND", health)
        T.check(health["last_error"]["utc"] is not None, health)
        T.check("PSU not connected" in health["reasons"], health)
        diagnostics = T.get_json(PORT, "/api/v1/diagnostics")
        connection = [c for c in diagnostics["checks"] if c["id"] == "usb.connection"][0]
        T.check(connection["level"] == "ERROR", connection)
        T.check(diagnostics["overall"] == "ERROR", diagnostics["overall"])
        # psuctl status: exit code 2 when not connected.
        psuctl("status", check_exit=2)
        health = wait_for(lambda: (lambda h: h if h["status"] == "ok" else None)(
            T.get_json(PORT, "/api/v1/health")), 30, "never reconnected")
        T.check(health["counters"]["reconnects"] >= 1, health)


def test_health_degraded_hard_flag():
    with T.Psud(PSUD, PORT, scenario("out-of-range.txt"), sample_ms=200).wait_ready() as d:
        seen = set()
        deadline = time.monotonic() + 15
        while time.monotonic() < deadline and "degraded" not in seen:
            health = T.get_json(PORT, "/api/v1/health")
            seen.add(health["status"])
            if health["status"] == "degraded":
                T.check("last sample has a hard quality flag" in health["reasons"] or
                        "last sample is stale" in health["reasons"], health)
            time.sleep(0.05)
        T.check("degraded" in seen, "states seen: %s\n%s" % (seen, d.read_log()))
        health = T.get_json(PORT, "/api/v1/health")
        T.check(health["counters"]["hard_flagged_samples"] > 0, health)


def test_host_header_dns_rebinding():
    with T.Psud(PSUD, PORT, scenario("idle.txt")).wait_ready():
        def status_for(host):
            request = "GET /api/v1/telemetry/latest HTTP/1.1\r\nHost: %s\r\n\r\n" % host
            return T.http_get(PORT, None, raw_request=request.encode())[0]
        T.check(status_for("evil.example") == 403, "evil.example accepted")
        T.check(status_for("evil.example:%d" % PORT) == 403, "evil:port accepted")
        T.check(status_for("127.0.0.1.nip.io:%d" % PORT) == 403, "nip.io accepted")
        T.check(status_for("127.0.0.1:%d" % PORT) == 200, "own host rejected")
        T.check(status_for("localhost:%d" % PORT) == 200, "localhost rejected")
        T.check(status_for("[::1]:%d" % PORT) == 200, "[::1] rejected")
        # The GUI (libcurl) and widget (QML XMLHttpRequest) send Host 127.0.0.1:PORT,
        # psudtest sends 127.0.0.1 without a port; both must work.
        T.check(status_for("127.0.0.1") == 200, "host without port rejected")
        status, _, _, _ = T.http_get(
            PORT, None, raw_request=b"GET /api/v1/health HTTP/1.0\r\n\r\n")
        T.check(status == 200, "request without Host rejected")


def test_non_loopback_requires_flag():
    tmp = tempfile.mkdtemp(prefix="psud-it-")
    result = subprocess.run([PSUD, "--simulate", scenario("idle.txt"), "--database",
                             os.path.join(tmp, "a.db"), "--port", str(PORT),
                             "--listen", "0.0.0.0", "--log-stderr"],
                            capture_output=True, timeout=10)
    T.check(result.returncode != 0, "psud started on 0.0.0.0 without flag")
    T.check(b"--allow-non-loopback" in result.stderr, result.stderr)
    with T.Psud(PSUD, PORT, scenario("idle.txt"),
                extra=["--listen", "0.0.0.0", "--allow-non-loopback"]).wait_ready() as d:
        T.check("reachable from other hosts" in d.read_log(), d.read_log())
        diagnostics = T.get_json(PORT, "/api/v1/diagnostics")
        listen = [c for c in diagnostics["checks"] if c["id"] == "config.listen"][0]
        T.check(listen["level"] == "WARNING", listen)
        request = b"GET /api/v1/health HTTP/1.1\r\nHost: 0.0.0.0:%d\r\n\r\n" % PORT
        T.check(T.http_get(PORT, None, raw_request=request)[0] == 200,
                "listen address rejected as Host")


def test_diagnostics_stored_in_database():
    with T.Psud(PSUD, PORT, scenario("idle.txt"), sample_ms=200).wait_ready() as d:
        first = T.get_json(PORT, "/api/v1/diagnostics")
        T.check(first["stored"] is True, first)
        second = T.get_json(PORT, "/api/v1/diagnostics")
        T.check(second["stored"] is False, "stored twice within 60 s")
        ids = [c["id"] for c in first["checks"]]
        for required in ("usb.device", "usb.connection", "data.freshness", "db.schema",
                         "db.writes", "disk.free", "config.listen", "config.capture"):
            T.check(required in ids, "missing check %s" % required)
        rows = wait_for(lambda: d.query("SELECT overall, report_json FROM diagnostics"),
                        5, "diagnostics not written")
    T.check(len(rows) == 1, rows)
    report = json.loads(rows[0][1])
    T.check(report["overall"] == rows[0][0] == first["overall"], rows[0][0])
    T.check("stored" not in report, "stored flag persisted")


def test_psuctl_diagnose_reports():
    root, env = fake_install_root()
    with T.Psud(PSUD, PORT, scenario("idle.txt")).wait_ready():
        wait_for(lambda: T.get_json(PORT, "/api/v1/health")["status"] == "ok", 5, "not ok")
        # The simulation gives INFO (data source), the fake installation is complete.
        result = psuctl("diagnose", "--json", env=env, check_exit=0)
        report = json.loads(result.stdout)
        T.check(report["overall"] == "INFO", report["overall"])
        T.check(report["api"]["reachable"] is True, report["api"])
        T.check(report["daemon"]["source"] == "simulated", report["daemon"])
        T.check(report["version"]["api"]["revision"] >= 6, report["version"])
        levels = {c["id"]: c["level"] for c in report["client_checks"]}
        for check_id in ("client.api", "client.systemd", "client.systemd_enabled",
                         "client.udev_rule", "client.files", "client.versions",
                         "client.config", "client.gui", "client.desktop",
                         "client.url_handler", "client.widget"):
            T.check(levels.get(check_id) == "OK", "%s: %s" % (check_id, levels))
        T.check(levels.get("client.user_group") == "INFO", levels)

        # No udev rule: ERROR and exit code 2.
        os.unlink(os.path.join(root, "usr/lib/udev/rules.d/99-msi-psu.rules"))
        result = psuctl("diagnose", "--json", env=env, check_exit=2)
        report = json.loads(result.stdout)
        levels = {c["id"]: c["level"] for c in report["client_checks"]}
        T.check(levels["client.udev_rule"] == "ERROR", levels)

        # Text and HTML report.
        text = psuctl("diagnose", env=env, check_exit=2).stdout.decode()
        T.check("Overall result: ERROR" in text and "udev rule" in text, text)
        html_path = os.path.join(root, "report.html")
        psuctl("diagnose", "--html", html_path, env=env, check_exit=2)
        validate_html(html_path)


class _Checker(html.parser.HTMLParser):
    VOID = {"meta", "br", "img", "hr", "input", "link"}

    def __init__(self):
        super().__init__()
        self.stack = []
        self.errors = []
        self.text = []

    def handle_starttag(self, tag, attrs):
        if tag in ("script", "link", "img", "iframe", "object"):
            self.errors.append("external-capable tag <%s>" % tag)
        for name, value in attrs:
            if name in ("src", "href") or (value or "").startswith(("http:", "https:")):
                self.errors.append("external reference %s=%s" % (name, value))
        if tag not in self.VOID:
            self.stack.append(tag)

    def handle_endtag(self, tag):
        if not self.stack or self.stack[-1] != tag:
            self.errors.append("unbalanced </%s>, open: %s" % (tag, self.stack[-3:]))
        else:
            self.stack.pop()

    def handle_data(self, data):
        self.text.append(data)


def validate_html(path):
    with open(path, encoding="utf-8") as handle:
        content = handle.read()
    T.check(content.startswith("<!DOCTYPE html>"), "missing doctype")
    T.check("url(" not in content and "@import" not in content, "CSS loads resources")
    checker = _Checker()
    checker.feed(content)
    checker.close()
    T.check(not checker.errors, checker.errors[:5])
    T.check(not checker.stack, "unclosed tags: %s" % checker.stack)
    text = "".join(checker.text)
    T.check("Overall result" in text and "PSU connection" in text, "report text missing")


def test_psuctl_unreachable_and_usage():
    result = psuctl("status", port=19439)
    T.check(result.returncode == 3, "exit %d" % result.returncode)
    T.check("cannot connect" in result.stderr.decode(), result.stderr)
    result = psuctl("diagnose", "--json", "--no-client-checks", port=19439)
    T.check(result.returncode == 3, "exit %d" % result.returncode)
    report = json.loads(result.stdout)
    T.check(report["overall"] == "CRITICAL" and report["daemon"] is None, report)
    T.check(psuctl("frobnicate").returncode == 64, "bad command accepted")


def test_psuctl_export_paging():
    tmp = tempfile.mkdtemp(prefix="psud-it-")
    database = os.path.join(tmp, "telemetry.db")
    # psud first creates the schema and marks the database as simulated.
    with T.Psud(PSUD, PORT, scenario("idle.txt"), database=database).wait_ready():
        pass
    base = 1_700_000_000
    connection = sqlite3.connect(database)
    connection.execute("DELETE FROM telemetry")
    rows = [(base + i, 100.0 + (i % 50), 90.0, 35.0, 12.0, 10.0, 5.0, 1.0, 3.3, 1.0,
             800.0, 0) for i in range(25000)]
    # Three samples within the same second (sampling < 1 s) and one with a flag.
    rows += [(base + 30000, 1.0, 90, 35, 12, 1, 5, 1, 3.3, 1, 800, 0)] * 3
    rows.append((base + 30001, 5000.0, 90, 35, 12, 1, 5, 1, 3.3, 1, 800, 257))
    connection.executemany(
        "INSERT INTO telemetry(timestamp_utc,total_power_w,efficiency_percent,"
        "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,voltage_3v3,"
        "current_3v3,fan_rpm,quality) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", rows)
    connection.commit()
    connection.close()
    with T.Psud(PSUD, PORT, scenario("idle.txt"), database=database).wait_ready():
        csv_path = os.path.join(tmp, "export.csv")
        psuctl("export", "--from", str(base), "--to", str(base + 30001),
               "--output", csv_path, check_exit=0)
        with open(csv_path) as handle:
            lines = handle.read().splitlines()
        T.check(lines[0].startswith("timestamp_utc,time_local,total_power_w"), lines[0])
        T.check(len(lines) - 1 == 25004, "exported %d rows" % (len(lines) - 1))
        stamps = [int(line.split(",", 1)[0]) for line in lines[1:]]
        T.check(stamps == sorted(stamps), "export not in ascending order")
        T.check(stamps.count(base + 30000) == 3, "same-second rows lost")
        T.check(lines[-1].endswith(",257"), lines[-1])
        json_out = psuctl("export", "--from", str(base + 24990), "--to",
                          str(base + 30001), "--format", "json", check_exit=0)
        data = json.loads(json_out.stdout)
        T.check(data["count"] == 14 == len(data["telemetry"]), data["count"])
        T.check(data["telemetry"][-1]["quality"] == 257, data["telemetry"][-1])


def test_capture_dump_replay_roundtrip():
    with T.Psud(PSUD, PORT, scenario("load-ramp.txt"), sample_ms=100,
                extra=["--capture-raw-frames", "40"]).wait_ready():
        time.sleep(1.5)
        replay_path = os.path.join(tempfile.mkdtemp(prefix="psud-it-"), "replay.txt")
        psuctl("capture", "dump", "--replay", "--output", replay_path, check_exit=0)
        raw = json.loads(psuctl("capture", "dump", check_exit=0).stdout)
    powers = set()
    for frame in raw["frames"]:
        if frame["decoded"]:
            powers.add(frame["decoded"]["total_power_w"])
    with open(replay_path) as handle:
        content = handle.read()
    T.check("handshake " in content and content.count("\nframe ") >= 10, content[:500])
    with T.Psud(PSUD, PORT, replay_path, sample_ms=100).wait_ready():
        time.sleep(0.5)
        latest = T.get_json(PORT, "/api/v1/telemetry/latest")
    T.check(latest["telemetry"] is not None, latest)
    T.check(latest["telemetry"]["total_power_w"] in powers,
            "%s not among captured %s" % (latest["telemetry"]["total_power_w"],
                                          sorted(powers)[:10]))
    # Bez przechwytywania: czytelny komunikat i kod 2.
    with T.Psud(PSUD, PORT, scenario("idle.txt")).wait_ready():
        result = psuctl("capture", "dump", check_exit=2)
        T.check("disabled" in result.stderr.decode(), result.stderr)


def test_capture_on_off_config():
    root, env = fake_install_root()
    config = os.path.join(root, "etc/psud.conf")
    with open(config, "a") as handle:
        handle.write("# komentarz zostaje\n")
    psuctl("capture", "on", "300", "--config", config, env=env, check_exit=0)
    with open(config) as handle:
        content = handle.read()
    T.check('--port 9187 --capture-raw-frames 300"' in content, content)
    T.check("# komentarz zostaje" in content, content)
    backups = [n for n in os.listdir(os.path.join(root, "etc")) if ".backup." in n]
    T.check(len(backups) == 1, backups)
    with open(os.path.join(root, "fake-tools", "restart.log")) as handle:
        T.check("restart psud.service" in handle.read(), "no restart")
    time.sleep(1.1)  # a different backup name (seconds in the timestamp)
    psuctl("capture", "off", "--config", config, "--no-restart", env=env, check_exit=0)
    with open(config) as handle:
        content = handle.read()
    T.check("--capture-raw-frames" not in content, content)
    T.check('--listen 127.0.0.1 --port 9187"' in content, content)


def test_robustness_and_concurrency():
    with T.Psud(PSUD, PORT, scenario("idle.txt"), sample_ms=200).wait_ready() as d:
        wait_for(lambda: T.get_json(PORT, "/api/v1/health")["status"] == "ok", 5,
                 "not ok before fuzz")
        rng = random.Random(1234)
        answered = {}
        targets = [b"/api/v1/health", b"/api/v1/diagnostics", b"/api/v1/version",
                   b"/api/v1/telemetry/latest", b"/api/v1/health?x=" + b"A" * 3000]
        for index in range(2000):
            kind = index % 5
            if kind == 0:
                payload = bytes(rng.getrandbits(8) for _ in range(rng.randint(1, 600)))
            elif kind == 1:
                # No 0 byte: the server looks for the end of headers in C text, so
                # a NUL means "incomplete request" and a close after 1 s (as 1.2.0).
                payload = b"GET " + rng.choice(targets) + b" HTTP/1.1\r\nHost: " + \
                    bytes(rng.randint(1, 255) for _ in range(rng.randint(0, 300))) + \
                    b"\r\n\r\n"
            elif kind == 2:
                payload = b"GET " + rng.choice(targets) + b" HTTP/1.1\r\n" + \
                    b"X: " + b"B" * rng.randint(3000, 5000) + b"\r\n\r\n"
            elif kind == 3:
                payload = b"GET " + rng.choice(targets) + b"\r\n"  # no end of headers
            else:
                payload = b"GET " + rng.choice(targets) + b" HTTP/1.1\r\nHost:\t[::1]:%d\r\n\r\n" % PORT
            try:
                with socket.create_connection(("127.0.0.1", PORT), timeout=2) as sock:
                    sock.sendall(payload)
                    if kind in (0, 3):
                        # Garbage without an end of headers, or an abandoned request:
                        # the server closes it after 1 s; the client does not wait.
                        continue
                    sock.settimeout(2)
                    data = b""
                    while True:
                        chunk = sock.recv(65536)
                        if not chunk:
                            break
                        data += chunk
                    code = data[9:12].decode(errors="replace") if data else "closed"
                    answered[code] = answered.get(code, 0) + 1
            except OSError:
                pass
        print("    fuzz: responses %s" % sorted(answered.items()))
        T.check(answered.get("403", 0) > 0 and answered.get("200", 0) > 0, answered)
        T.check(d.process.poll() is None, "psud died:\n" + d.read_log())
        health = T.get_json(PORT, "/api/v1/health")
        T.check(health["status"] in ("ok", "degraded"), "health after fuzz: %s" % health)

        results = []
        lock = threading.Lock()

        def client(number):
            target = ["/api/v1/health", "/api/v1/diagnostics", "/api/v1/version",
                      "/api/v1/telemetry/latest"][number % 4]
            try:
                status, _, body, elapsed = T.http_get(PORT, target, timeout=10)
                ok = status == 503 or (status == 200 and json.loads(body) is not None)
            except Exception as exc:  # noqa: BLE001
                ok, elapsed = False, 99.0
                status = str(exc)
            with lock:
                results.append((ok, elapsed, status))

        threads = [threading.Thread(target=client, args=(n,)) for n in range(100)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        failures = [r for r in results if not r[0]]
        worst = max(r[1] for r in results)
        print("    100 clients: %d OK, %d x 503, worst %.3f s" % (
            sum(1 for r in results if r[2] == 200),
            sum(1 for r in results if r[2] == 503), worst))
        T.check(not failures, failures[:5])
        T.check(worst < 2.0, "slow response %.3f s" % worst)
        T.check(d.process.poll() is None, "psud died")


if __name__ == "__main__":
    for binary in (PSUD, PSUCTL):
        if not os.access(binary, os.X_OK):
            print("missing %s" % binary)
            sys.exit(1)
    sys.exit(T.run([
        test_health_ok_version_and_age,
        test_health_disconnected_and_reconnect,
        test_health_degraded_hard_flag,
        test_host_header_dns_rebinding,
        test_non_loopback_requires_flag,
        test_diagnostics_stored_in_database,
        test_psuctl_diagnose_reports,
        test_psuctl_unreachable_and_usage,
        test_psuctl_export_paging,
        test_capture_dump_replay_roundtrip,
        test_capture_on_off_config,
        test_robustness_and_concurrency,
    ]))
