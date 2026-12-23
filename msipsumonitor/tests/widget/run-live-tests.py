#!/usr/bin/env python3
"""Widget tests on the real QML code (outside a Plasma session).

1. Copies the widget's contents/ui/ to a temporary directory and removes from main.qml
   assignments to the attached Plasmoid object (icon/title/status/
   contextualActions) that the stubs cannot reproduce.
2. Starts a fake API server (modes controlled by the test through /_control)
   and - with --psud - a real psud on the simulator.
3. Runs qmltestrunner with tst_widget_live.qml and the stubs from stubs/.

Usage:
  python3 -I run-live-tests.py [--psud PATH/psud] [--shots DIRECTORY] [TEST...]
"""
import argparse
import http.server
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
UI = os.path.normpath(os.path.join(
    HERE, "..", "..", "packaging", "plasma",
    "io.github.pawel.msipsumonitor.power", "contents", "ui"))
QT_BIN = os.environ.get("QT_BIN", "/usr/lib/qt6/bin")

SCENARIO = """# Scenariusz testu widgetu F7 (syntetyczny)
values P=412 EFF=92 T=41.5 FAN=620 V12=12.08 I12=31.2
repeat 7
values P=412 EFF=92 T=41.5 FAN=620 V12=30 I12=31.2
repeat 5
disconnect 7000
values P=380 EFF=91 T=40 FAN=600 V12=12.05 I12=29
repeat 100000
"""


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def load_translations(lang):
    """Dictionary msgid -> text or [plural forms] from the packaged .mo file."""
    if lang == "en":
        return {}
    import gettext
    mo = os.path.join(UI, "..", "locale", lang, "LC_MESSAGES",
                      "plasma_applet_io.github.pawel.msipsumonitor.power.mo")
    with open(mo, "rb") as f:
        cat = gettext.GNUTranslations(f)._catalog
    out = {}
    for key, value in cat.items():
        if key == "":
            continue
        if isinstance(key, tuple):
            out.setdefault(key[0], [None, None, None])[key[1]] = value
        else:
            out[key] = value
    return out


def transform_main(text):
    text = re.sub(r"\n    Plasmoid\.icon:[^\n]*", "", text)
    text = re.sub(r"\n    Plasmoid\.title:[^\n]*", "", text)
    text = re.sub(r"\n    Plasmoid\.status:[^\n]*\n[^\n]*", "", text)
    text = re.sub(r"\n    Plasmoid\.contextualActions: \[.*?\n    \]", "", text, flags=re.S)
    if "Plasmoid.icon" in text or "contextualActions" in text:
        raise SystemExit("transform_main: Plasmoid assignments not removed")
    return text


class Fake:
    mode = "ok"
    age = 0
    psud = None
    # API revision (3 = psud 1.4.0, 7 = psud 1.8.0), events, session.
    revision = 3
    events = []
    session = None
    next_session = 1
    posts = []


def telemetry(quality=0):
    return {"timestamp_utc": int(time.time()) - Fake.age, "total_power_w": 412.4,
            "efficiency_percent": 92.1, "temperature_c": 41.5,
            "rails": {"12v": {"voltage_v": 12.08, "current_a": 31.2},
                      "5v": {"voltage_v": 4.98, "current_a": 2.0},
                      "3v3": {"voltage_v": 3.33, "current_a": 1.1}},
            "fan_rpm": 620.0, "quality": quality}


def health(status, reasons=(), db="open", age=0, last_error=None):
    return {"status": status, "reasons": list(reasons), "source": "simulated",
            "connected": status != "disconnected", "server_time_utc": int(time.time()),
            "last_sample": {"timestamp_utc": int(time.time()) - age, "age_seconds": age,
                            "quality": 0, "stale": age > 5},
            "stale_after_seconds": 5, "last_error": last_error,
            "reconnect_in_seconds": 2 if status == "disconnected" else None,
            "database": {"api_connection": db, "last_flush_ok": db == "open"}}


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, *args):
        pass

    def send(self, code, obj=None, raw=None):
        body = raw if raw is not None else json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        path, _, _ = self.path.partition("?")
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length).decode("utf-8", "replace") if length else ""
        Fake.posts.append({"path": path, "body": body,
                           "client": self.headers.get("X-PSU-Client"),
                           "content_type": self.headers.get("Content-Type"),
                           "origin": self.headers.get("Origin")})
        if Fake.revision < 7 or Fake.mode != "ok":
            return self.send(404, {"error": "not found"})
        now = int(time.time())
        if path == "/api/v1/sessions/start":
            if Fake.session is not None:
                return self.send(409, {"error": "session already active", "active_session_id": Fake.session["id"]})
            profile = json.loads(body or "{}").get("profile", "custom")
            Fake.session = {"id": Fake.next_session, "profile": profile, "builtin_profile": True,
                            "name": "", "note": "", "start_utc": now - 65, "stop_utc": None,
                            "active": True, "duration_seconds": 65, "source": "simulated",
                            "start_client": self.headers.get("X-PSU-Client"), "stop_client": None}
            Fake.next_session += 1
            return self.send(200, {"session": Fake.session})
        if path == "/api/v1/sessions/stop":
            if Fake.session is None:
                return self.send(409, {"error": "no active session"})
            stopped = dict(Fake.session, stop_utc=now, active=False)
            Fake.session = None
            return self.send(200, {"session": stopped})
        return self.send(405, {"error": "GET required"})

    def do_GET(self):
        path, _, query = self.path.partition("?")
        if path == "/_control/mode":
            Fake.mode = query.split("=", 1)[1]
            return self.send(200, {"mode": Fake.mode})
        if path == "/_control/rev":
            Fake.revision = int(query.split("=", 1)[1])
            return self.send(200, {"revision": Fake.revision})
        if path == "/_control/add-event":
            args = dict(kv.split("=", 1) for kv in query.split("&") if "=" in kv)
            event = {"id": len(Fake.events) + 1, "type": args.get("type", "threshold"),
                     "rule": "power_high", "parameter": "total_power_w",
                     "level": args.get("level", "warning"), "start_utc": int(time.time()) - 5,
                     "end_utc": None, "active": True, "duration_seconds": 5, "value": 1612,
                     "threshold": 1600, "occurrences": 1,
                     "description": "Threshold exceeded: total_power_w above 1600 W (test %d)"
                                    % (len(Fake.events) + 1)}
            Fake.events.append(event)
            return self.send(200, event)
        if path == "/_control/posts":
            return self.send(200, {"posts": Fake.posts})
        if path == "/_control/stop-psud":
            if Fake.psud is not None:
                Fake.psud.terminate()
            return self.send(200, {"stopped": Fake.psud is not None})
        m = Fake.mode
        if m == "hang":
            time.sleep(5)
            return
        if path == "/api/v1/version":
            daemon = "1.8.0-fake" if Fake.revision >= 7 else "1.4.0-fake"
            return self.send(200, {"daemon": daemon, "api": {"path": "/api/v1", "revision": Fake.revision}})
        if Fake.revision >= 6 and path == "/api/v1/events" and m == "ok":
            return self.send(200, {"from": 0, "to": int(time.time()), "events": Fake.events[-500:],
                                   "truncated": False})
        if Fake.revision >= 7 and path == "/api/v1/sessions/current" and m == "ok":
            return self.send(200, {"session": Fake.session, "writable": True, "source": "simulated"})
        if path == "/api/v1/energy/today":
            return self.send(200, {"energy": {"valid": True, "reported_energy_kwh": 2.1,
                                              "estimated_input_energy_kwh": 2.31,
                                              "input_coverage_seconds": 3600}})
        if path == "/api/v1/energy/total":
            return self.send(200, {"energy": {"valid": True, "reported_energy_kwh": 120.0,
                                              "estimated_input_energy_kwh": 131.6,
                                              "input_coverage_seconds": 99999}})
        if m == "forbidden":
            return self.send(403, {"error": "host not allowed"})
        if m == "badjson":
            return self.send(200, raw=b"{oops")
        if path == "/api/v1/health":
            if m == "old":
                return self.send(404, {"error": "not found"})
            if m == "ok":
                return self.send(200, health("ok"))
            if m == "warning":
                return self.send(200, health("degraded", ["hard quality flag"]))
            if m == "stale":
                return self.send(200, health("degraded", ["stale sample"], age=40))
            if m == "disconnected":
                return self.send(200, health("disconnected", ["psu disconnected"],
                                             last_error={"code": -4, "name": "PSU_ERR_NOT_FOUND"}))
            if m == "error":
                return self.send(200, health("error", ["database unavailable"], db="unavailable"))
        if path == "/api/v1/telemetry/latest":
            if m == "disconnected":
                return self.send(200, {"connected": False, "telemetry": None,
                                       "source": "simulated", "age_seconds": None})
            if m == "old":
                t = telemetry()
                del t["quality"]
                return self.send(200, {"connected": True, "telemetry": t})
            q = 0x0001 | (1 << 8) if m == "warning" else 0
            age = 40 if m == "stale" else 0
            return self.send(200, {"connected": True, "telemetry": telemetry(q),
                                   "source": "simulated", "age_seconds": age})
        return self.send(404, {"error": "not found"})


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--psud", help="path to a built psud (test on a live daemon)")
    ap.add_argument("--shots", help="directory for screenshots of the representations")
    ap.add_argument("--lang", choices=["en", "pl"], default="en",
                    help="pl = texts from the packaged .mo (screenshots in Polish)")
    ap.add_argument("--keep", action="store_true")
    ap.add_argument("functions", nargs="*",
                    help="only the selected tests, e.g. test_15_session_start_stop")
    args = ap.parse_args()

    work = tempfile.mkdtemp(prefix="widget-test-")
    try:
        ui = os.path.join(work, "ui")
        shutil.copytree(UI, ui)
        with open(os.path.join(ui, "main.qml"), encoding="utf-8") as f:
            main_qml = transform_main(f.read())
        with open(os.path.join(ui, "main.qml"), "w", encoding="utf-8") as f:
            f.write(main_qml)
        shutil.copy(os.path.join(HERE, "tst_widget_live.qml"), work)

        fake_port = free_port()
        server = http.server.ThreadingHTTPServer(("127.0.0.1", fake_port), Handler)
        server.daemon_threads = True
        threading.Thread(target=server.serve_forever, daemon=True).start()

        psud_port = 0
        if args.psud:
            psud_port = free_port()
            scen = os.path.join(work, "scenario.txt")
            with open(scen, "w") as f:
                f.write(SCENARIO)
            Fake.psud = subprocess.Popen(
                [args.psud, "--simulate", scen, "--database", os.path.join(work, "sim.db"),
                 "--port", str(psud_port)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        shots = os.path.abspath(args.shots) if args.shots else ""
        if shots:
            os.makedirs(shots, exist_ok=True)
        with open(os.path.join(work, "testconfig.js"), "w") as f:
            f.write(".pragma library\n")
            f.write("var FAKE_URL = %s\n" % json.dumps("http://127.0.0.1:%d" % fake_port))
            f.write("var PSUD_URL = %s\n" % json.dumps("http://127.0.0.1:%d" % psud_port if psud_port else ""))
            f.write("var SHOTS = %s\n" % json.dumps(shots))
            f.write("var LANG = %s\n" % json.dumps(args.lang))
            f.write("var TR = %s\n" % json.dumps(load_translations(args.lang), ensure_ascii=False))

        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software")
        cmd = [os.path.join(QT_BIN, "qmltestrunner"), "-import", os.path.join(HERE, "stubs"),
               "-input", os.path.join(work, "tst_widget_live.qml")]
        cmd += ["WidgetLive::" + name for name in args.functions]
        rc = subprocess.call(cmd, env=env, cwd=work)
        if Fake.psud is not None and Fake.psud.poll() is None:
            Fake.psud.terminate()
            Fake.psud.wait(5)
        server.shutdown()
        return rc
    finally:
        if args.keep:
            print("working directory:", work)
        else:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
