"""Configuration file, time zone, sd_notify/watchdog and checks of the
installation in psuctl diagnose - on a running psud (simulator).

Usage: python3 -I test_config_system.py BUILD_DIR

Temporary databases and files, test ports 19485-19489. No USB, no
/var/lib/psud, no systemd (the test creates the NOTIFY_SOCKET). Data is
synthetic (NOT a hardware test):
  - --check-config: old PSUD_OPTIONS file, new keys, source precedence,
    errors with a line number (code 1), invalid time zone;
  - psud with --config: the keys work (port, sampling, read-only),
    bad file = psud exits with code 1 and does not open the port;
  - time zone: timezone key, old TZ from the environment (old unit),
    timezone = system; day boundaries in /api/v1/energy/today;
  - sd_notify: READY=1 after the API starts, STATUS, WATCHDOG=1 every half
    of WATCHDOG_USEC, no pings when the process is stopped (SIGSTOP),
    STOPPING=1 on shutdown;
  - psuctl capture on/off in a file with keys;
  - psuctl diagnose: current/old unit, copy of the unit in /etc, error
    in the configuration, permissions, old files in /usr/local.
"""
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import psudtest as T  # noqa: E402

BUILD = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build")
PSUD = os.path.join(BUILD, "psud")
PSUCTL = os.path.join(BUILD, "psuctl")
PORT = 19485
TMP = tempfile.mkdtemp(prefix="psud-config-")
SCENARIO = os.path.join(T.SYNTHETIC, "idle.txt")
LEGACY = ('PSUD_OPTIONS="--database /var/lib/psud/telemetry.db --sample-ms 1000 '
          '--flush-seconds 60 --listen 127.0.0.1 --port 9187"\n')


def write(name, text):
    path = os.path.join(TMP, name)
    with open(path, "w") as handle:
        handle.write(text)
    return path


def check_config(path, env=None):
    full_env = dict(os.environ)
    full_env.update(env or {})
    result = subprocess.run([PSUD, "--config", path, "--check-config"],
                            capture_output=True, env=full_env, timeout=20)
    return result.returncode, result.stdout.decode(), result.stderr.decode()


def setting(output, key):
    for line in output.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[0] == key:
            return line
    raise T.Failure("no %s in:\n%s" % (key, output))


def start(config, port, extra=(), env=None):
    database = os.path.join(TMP, "db-%d-%f.db" % (port, time.time()))
    full_env = dict(os.environ)
    full_env.update(env or {})
    log = open(os.path.join(TMP, "psud-%d.log" % port), "wb")
    process = subprocess.Popen([PSUD, "--config", config, "--database", database,
                                "--simulate", SCENARIO, "--log-stderr"] + list(extra),
                               stdout=log, stderr=log, env=full_env)
    return process, log


def wait_api(port, process, timeout=6.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise T.Failure("psud exited early (%d)" % process.returncode)
        try:
            return T.get_json(port, "/api/v1/version")
        except (OSError, T.Failure):
            time.sleep(0.05)
    raise T.Failure("API on %d did not start" % port)


def stop(process, log):
    if process.poll() is None:
        process.send_signal(signal.SIGCONT)
        process.terminate()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
    log.close()


# --------------------------------------------------------------------------


def test_check_config_formats():
    code, out, _ = check_config(write("legacy.conf", LEGACY))
    T.check(code == 0 and "Result: OK" in out, out)
    T.check("[PSUD_OPTIONS, line 1]" in setting(out, "sample_ms"), out)
    T.check("1000" in setting(out, "sample_ms"), out)

    text = ("# new format\n"
            "sample_ms = 500       # komentarz\n"
            "timezone = UTC\n"
            "api_read_only = yes\n"
            "LANG=C\n"
            'PSUD_OPTIONS="--sample-ms 2000"\n')
    code, out, _ = check_config(write("new.conf", text))
    T.check(code == 0, out)
    T.check("2000" in setting(out, "sample_ms") and "PSUD_OPTIONS, line 6" in
            setting(out, "sample_ms"), out)
    T.check("PSUD_OPTIONS (line 6) overrides the key on line 2" in out, out)
    T.check("LANG is not a psud setting" in out, out)
    T.check("yes" in setting(out, "api_read_only"), out)
    T.check("UTC" in setting(out, "timezone"), out)
    T.check("Result: OK (2 warning(s))" in out, out)

    code, out, err = check_config(write("missing.conf", ""), None)
    T.check(code == 0, out)
    code, out, _ = check_config(os.path.join(TMP, "does-not-exist.conf"))
    T.check(code == 0 and "not found - built-in defaults" in out, out)

    for text, expected in (("sampel_ms = 5\n", "line 1: unknown key 'sampel_ms'"),
                           ("port = 1\nport = 2\n", "line 2: key 'port' repeated"),
                           ("sample_ms = 50\n", "invalid value '50' for --sample-ms"),
                           ("listen = localhost\n", "invalid value 'localhost'"),
                           ("usb_retry = maybe\n", "yes or no"),
                           ('PSUD_OPTIONS="--bogus 1"\n', "unknown option --bogus"),
                           ('PSUD_OPTIONS="--config /x"\n', "--config is not allowed"),
                           ("timezone = Mars/Base\n", "time zone 'Mars/Base' not found"),
                           ("timezone = ../../etc/passwd\n", "invalid value"),
                           ("listen = 0.0.0.0\n", "outside 127.0.0.0/8"),
                           ("rules = /nonexistent/rules.conf\n", "does not exist")):
        code, out, _ = check_config(write("bad.conf", text))
        T.check(code == 1, "%r: exit %d\n%s" % (text, code, out))
        T.check(expected in out, "%r: %s" % (text, out))
        T.check("Result: ERRORS" in out, out)


def test_daemon_uses_config_file():
    config = write("daemon.conf", "port = %d\nsample_ms = 300\napi_read_only = yes\n"
                   "timezone = UTC\n" % PORT)
    process, log = start(config, PORT)
    try:
        wait_api(PORT, process)
        health = T.get_json(PORT, "/api/v1/health")
        T.check(health["sample_interval_ms"] == 300, health)
        current = T.get_json(PORT, "/api/v1/sessions/current")
        T.check(current.get("writable") is False, current)
        today = T.get_json(PORT, "/api/v1/energy/today")
        T.check(today["timezone"] == "UTC", today)
    finally:
        stop(process, log)
    # The command line takes precedence over the file.
    process, log = start(config, PORT + 1, extra=["--port", str(PORT + 1)])
    try:
        wait_api(PORT + 1, process)
    finally:
        stop(process, log)

    bad = write("daemon-bad.conf", "port = %d\nsampel_ms = 5\n" % PORT)
    result = subprocess.run([PSUD, "--config", bad, "--database",
                             os.path.join(TMP, "never.db"), "--simulate", SCENARIO],
                            capture_output=True, timeout=10)
    T.check(result.returncode == 1, result)
    T.check(b"line 2: unknown key 'sampel_ms'" in result.stderr, result.stderr)
    T.check(b"psud --config" in result.stderr, result.stderr)
    T.check(not os.path.exists(os.path.join(TMP, "never.db")), "database created")


def day_bounds(port):
    today = T.get_json(port, "/api/v1/energy/today")
    return today["timezone"], today["energy"]["day_start_utc"]


def expected_day_start(zone):
    """Start of the current day in the given zone (UTC epoch) - computed in Python."""
    code = ("import os,time,sys; os.environ['TZ']=sys.argv[1]; time.tzset(); "
            "t=time.localtime(); print(int(time.mktime((t.tm_year,t.tm_mon,t.tm_mday,"
            "0,0,0,0,0,-1))))")
    return int(subprocess.run([sys.executable, "-I", "-c", code, zone],
                              capture_output=True, check=True).stdout)


def test_timezone_sources():
    config = write("tz.conf", "port = %d\ntimezone = Asia/Tokyo\n" % PORT)
    process, log = start(config, PORT, env={"TZ": "America/New_York"})
    try:
        wait_api(PORT, process)
        zone, start_utc = day_bounds(PORT)
        T.check(zone == "Asia/Tokyo", zone)
        T.check(start_utc == expected_day_start("Asia/Tokyo"), (start_utc, zone))
    finally:
        stop(process, log)
    # No key: the old TZ from the environment (units up to 1.8.0 had TZ=Europe/Warsaw).
    config = write("tz-none.conf", "port = %d\n" % PORT)
    process, log = start(config, PORT, env={"TZ": "Europe/Warsaw"})
    try:
        wait_api(PORT, process)
        zone, start_utc = day_bounds(PORT)
        T.check(zone == "Europe/Warsaw", zone)
        T.check(start_utc == expected_day_start("Europe/Warsaw"), start_utc)
    finally:
        stop(process, log)
    # timezone = system: TZ from the environment is ignored.
    config = write("tz-system.conf", "port = %d\ntimezone = system\n" % PORT)
    env = dict(os.environ)
    env.pop("TZ", None)
    process, log = start(config, PORT, env={"TZ": "Asia/Tokyo"})
    try:
        wait_api(PORT, process)
        zone, start_utc = day_bounds(PORT)
        T.check(zone != "Asia/Tokyo", zone)
    finally:
        stop(process, log)


class NotifyListener:
    def __init__(self):
        self.path = os.path.join(TMP, "notify-%f.sock" % time.time())
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.sock.bind(self.path)
        self.sock.settimeout(0.2)
        self.messages = []

    def collect(self, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            try:
                data = self.sock.recv(4096)
                self.messages.append((time.monotonic(), data.decode()))
            except socket.timeout:
                pass

    def wait_for(self, text, timeout):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if any(text in message for _, message in self.messages):
                return True
            self.collect(0.2)
        return False

    def close(self):
        self.sock.close()
        os.unlink(self.path)


def test_sd_notify_and_watchdog():
    listener = NotifyListener()
    config = write("notify.conf", "port = %d\n" % PORT)
    env = {"NOTIFY_SOCKET": listener.path, "WATCHDOG_USEC": "2000000"}
    process, log = start(config, PORT, env=env)
    try:
        T.check(listener.wait_for("READY=1", 6), listener.messages)
        ready = [m for _, m in listener.messages if "READY=1" in m][0]
        T.check("STATUS=Started; API http://127.0.0.1:%d" % PORT in ready, ready)
        # After READY=1 the API already answers (Type=notify: restart returns once started).
        T.get_json(PORT, "/api/v1/version")
        T.check(listener.wait_for("STATUS=Reading simulated PSU data", 5), listener.messages)
        listener.messages.clear()
        listener.collect(3.2)
        pings = [t for t, m in listener.messages if m == "WATCHDOG=1"]
        T.check(len(pings) >= 2, "pings in 3.2 s: %d" % len(pings))
        T.check(all(0.7 <= b - a <= 1.4 for a, b in zip(pings, pings[1:])), pings)
        # A stopped process sends no pings - systemd will treat it as hung.
        os.kill(process.pid, signal.SIGSTOP)
        listener.collect(0.3)
        listener.messages.clear()
        listener.collect(2.5)
        T.check(not any(m == "WATCHDOG=1" for _, m in listener.messages),
                "pings while stopped: %r" % listener.messages)
        os.kill(process.pid, signal.SIGCONT)
        listener.messages.clear()
        T.check(listener.wait_for("WATCHDOG=1", 3), "no ping after SIGCONT")
        process.terminate()
        process.wait(timeout=10)
        listener.collect(0.5)
        T.check(any("STOPPING=1" in m for _, m in listener.messages), listener.messages)
        T.check(process.returncode == 0, process.returncode)
    finally:
        stop(process, log)
        listener.close()
    # Watchdog for another process (WATCHDOG_PID) - psud does not ping.
    listener = NotifyListener()
    env = {"NOTIFY_SOCKET": listener.path, "WATCHDOG_USEC": "1000000", "WATCHDOG_PID": "1"}
    process, log = start(config, PORT + 1, extra=["--port", str(PORT + 1)], env=env)
    try:
        T.check(listener.wait_for("READY=1", 6), listener.messages)
        listener.messages.clear()
        listener.collect(1.5)
        T.check(not any(m == "WATCHDOG=1" for _, m in listener.messages), listener.messages)
    finally:
        stop(process, log)
        listener.close()


def fake_root(unit_text, config_text):
    root = tempfile.mkdtemp(prefix="psuctl-f9-", dir=TMP)
    files = {
        "usr/lib/libpsu.so.1": "",
        "usr/lib/systemd/system/psud.service": unit_text,
        "usr/lib/sysusers.d/psud.conf": "u psud - - /var/lib/psud\n",
        "usr/lib/udev/rules.d/99-msi-psu.rules":
            'SUBSYSTEM=="usb", ATTR{idVendor}=="0db0", ATTR{idProduct}=="c9eb", '
            'MODE="0660", GROUP="psud"\n',
        "etc/psud.conf": config_text,
    }
    for relative, content in files.items():
        path = os.path.join(root, relative)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as handle:
            handle.write(content)
    os.chmod(os.path.join(root, "etc/psud.conf"), 0o644)
    os.makedirs(os.path.join(root, "usr/bin"))
    os.symlink(PSUD, os.path.join(root, "usr/bin/psud"))
    tools = os.path.join(root, "fake-tools")
    os.makedirs(tools)
    systemctl = os.path.join(tools, "systemctl")
    with open(systemctl, "w") as handle:
        handle.write('#!/bin/sh\ncase "$1" in\n  is-active) echo active ;;\n'
                     '  is-enabled) echo enabled ;;\n  restart) echo "$@" >> '
                     '"$(dirname "$0")/restart.log" ;;\nesac\nexit 0\n')
    os.chmod(systemctl, 0o755)
    env = {"PSUCTL_ROOT": root, "PSUCTL_SYSTEMCTL": systemctl,
           "PSUCTL_XDG_MIME": os.path.join(tools, "no-xdg-mime"),
           "HOME": os.path.join(root, "home"), "XDG_CONFIG_HOME": os.path.join(root, "cfg")}
    return root, env


def psuctl(args, env, port):
    full_env = dict(os.environ)
    full_env.update(env)
    return subprocess.run([PSUCTL, "--port", str(port)] + args, capture_output=True,
                          env=full_env, timeout=60)


def client_line(output, title):
    for line in output.splitlines():
        if title in line:
            return line
    raise T.Failure("no %r in:\n%s" % (title, output))


def test_diagnose_installation_checks():
    unit_f9 = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..",
                                "packaging", "systemd", "psud.service")).read()
    unit_old = ("[Service]\nType=simple\nEnvironmentFile=-/etc/psud.conf\n"
                "Environment=TZ=Europe/Warsaw\nExecStart=/usr/bin/psud $PSUD_OPTIONS\n")
    with T.Psud(PSUD, PORT + 2, SCENARIO).wait_ready():
        root, env = fake_root(unit_f9, "timezone = UTC\n")
        out = psuctl(["diagnose"], env, PORT + 2).stdout.decode()
        T.check("[OK      ] psud.service unit: current version" in out, out)
        line = client_line(out, "Configuration /etc/psud.conf")
        T.check("[OK" in line and "time zone: UTC" in line, line)
        T.check("[OK      ] File versions" in out, out)
        T.check("MsiPsuMonitor autostart: disabled" in out, out)

        root, env = fake_root(unit_old, LEGACY)
        os.makedirs(os.path.join(root, "etc/systemd/system/psud.service.d"))
        with open(os.path.join(root, "etc/systemd/system/psud.service.d/local.conf"), "w") as h:
            h.write("[Service]\nNice=5\n")
        with open(os.path.join(root, "etc/systemd/system/psud.service"), "w") as h:
            h.write(unit_old)
        os.makedirs(os.path.join(root, "usr/local/bin"))
        open(os.path.join(root, "usr/local/bin/psud"), "w").close()
        os.chmod(os.path.join(root, "etc/psud.conf"), 0o666)
        out = psuctl(["diagnose"], env, PORT + 2).stdout.decode()
        T.check("[INFO    ] psud.service unit: unit from before psud 1.9.0" in out, out)
        T.check("time zone from Environment=TZ" in out, out)
        T.check("[WARNING ] Unit copy in /etc" in out, out)
        T.check("[INFO    ] psud.service drop-in" in out and "local.conf" in out, out)
        T.check("[WARNING ] Old files in /usr/local: /usr/local/bin/psud" in out, out)
        T.check("[WARNING ] File permissions" in out and "mode 666" in out, out)

        root, env = fake_root(unit_f9, "sampel_ms = 5\n")
        result = psuctl(["diagnose"], env, PORT + 2)
        line = client_line(result.stdout.decode(), "Configuration /etc/psud.conf")
        T.check("[ERROR" in line and "unknown key 'sampel_ms'" in line, line)
        T.check(result.returncode == 2, result.returncode)


def test_capture_toggle_with_keys():
    root, env = fake_root("[Service]\n", "# file with keys\nport = 9187\n"
                          "capture_raw_frames = 0\n"
                          'PSUD_OPTIONS="--sample-ms 1000 --capture-raw-frames 50"\n')
    config = os.path.join(root, "etc/psud.conf")
    result = psuctl(["capture", "on", "300", "--config", config, "--no-restart"], env, PORT)
    T.check(result.returncode == 0, result)
    text = open(config).read()
    T.check("capture_raw_frames = 300\n" in text, text)
    T.check('PSUD_OPTIONS="--sample-ms 1000"' in text, text)
    T.check("# file with keys" in text and "port = 9187" in text, text)
    code, out, _ = check_config(config)
    T.check(code == 0 and "300" in setting(out, "capture_raw_frames"), out)
    time.sleep(1.1)
    result = psuctl(["capture", "off", "--config", config, "--no-restart"], env, PORT)
    T.check(result.returncode == 0, result)
    T.check("capture_raw_frames = 0\n" in open(config).read(), open(config).read())
    # A file without PSUD_OPTIONS and without the key: the key is appended (new format).
    root, env = fake_root("[Service]\n", "port = 9187")
    config = os.path.join(root, "etc/psud.conf")
    result = psuctl(["capture", "on", "--config", config, "--no-restart"], env, PORT)
    T.check(result.returncode == 0, result)
    text = open(config).read()
    T.check(text == "port = 9187\ncapture_raw_frames = 600\n", repr(text))


if __name__ == "__main__":
    for binary in (PSUD, PSUCTL):
        if not os.access(binary, os.X_OK):
            print("missing %s" % binary)
            sys.exit(1)
    socket.setdefaulttimeout(10)
    try:
        status = T.run([test_check_config_formats, test_daemon_uses_config_file,
                        test_timezone_sources, test_sd_notify_and_watchdog,
                        test_diagnose_installation_checks, test_capture_toggle_with_keys])
    finally:
        shutil.rmtree(TMP, ignore_errors=True)
    sys.exit(status)
