"""API resilience to slow clients and 100 simultaneous clients.

Usage: python3 -I test_slow_client.py PSUD [--no-simulate] [--port N]

--no-simulate allows measuring an old psud version (without simulation mode);
psud then runs without a PSU and the API returns connected:false.
"""
import argparse
import json
import os
import socket
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import psudtest as T  # noqa: E402


def drip_client(port, stop_event, interval=0.3):
    """Sends a request one byte at a time; never finishes it."""
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=30) as sock:
            for byte in b"GET /api/v1/telemetry/latest HTTP/1.1\r\nX-Slow: " + b"a" * 4000:
                if stop_event.is_set():
                    return
                sock.send(bytes([byte]))
                time.sleep(interval)
    except OSError:
        pass


def stalled_reader(port, stop_event):
    """Sends a complete request for a large history and does not read the response."""
    try:
        sock = socket.create_connection(("127.0.0.1", port), timeout=30)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
        sock.sendall(b"GET /api/v1/telemetry/history?limit=10000 HTTP/1.1\r\n\r\n")
        stop_event.wait(15)
        sock.close()
    except OSError:
        pass


def measure_during_slow_clients(port, seconds=4.0):
    stop = threading.Event()
    threads = [threading.Thread(target=drip_client, args=(port, stop)) for _ in range(5)]
    threads.append(threading.Thread(target=stalled_reader, args=(port, stop)))
    for thread in threads:
        thread.daemon = True
        thread.start()
    time.sleep(0.5)
    worst = 0.0
    errors = 0
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            status, _, body, elapsed = T.http_get(port, "/api/v1/telemetry/latest", timeout=15)
            json.loads(body)
            if status != 200:
                errors += 1
        except (OSError, ValueError):
            errors += 1
            elapsed = 15.0
        worst = max(worst, elapsed)
        time.sleep(0.1)
    stop.set()
    return worst, errors


def parallel_clients(port, count=100):
    results = []
    lock = threading.Lock()

    def worker(index):
        target = "/api/v1/telemetry/history?limit=50" if index % 2 else "/api/v1/telemetry/latest"
        try:
            status, _, body, elapsed = T.http_get(port, target, timeout=10)
            json.loads(body)
            ok = status == 200
        except (OSError, ValueError):
            ok, elapsed = False, 10.0
        with lock:
            results.append((ok, elapsed))

    threads = [threading.Thread(target=worker, args=(i,)) for i in range(count)]
    start = time.monotonic()
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    total = time.monotonic() - start
    return sum(1 for ok, _ in results if ok), max(e for _, e in results), total


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("psud")
    parser.add_argument("--no-simulate", action="store_true")
    parser.add_argument("--port", type=int, default=19401)
    parser.add_argument("--report-only", action="store_true",
                        help="only print measurements (for an old version)")
    args = parser.parse_args()
    scenario = None if args.no_simulate else os.path.join(T.SYNTHETIC, "idle.txt")

    with T.Psud(args.psud, args.port, scenario=scenario,
                legacy=args.no_simulate).wait_ready() as daemon:
        time.sleep(1.0)
        worst, errors = measure_during_slow_clients(args.port)
        print("slow clients: worst latency of a normal client %.3f s, errors %d" % (worst, errors))
        ok, worst_parallel, total = parallel_clients(args.port)
        print("100 parallel clients: %d OK, worst %.3f s, total %.3f s" % (ok, worst_parallel, total))
        alive = daemon.process.poll() is None
    if args.report_only:
        return 0
    failures = []
    if worst >= 0.1:
        failures.append("normal client waited %.3f s (limit 0.1 s)" % worst)
    if errors:
        failures.append("%d failed requests during slow clients" % errors)
    if ok != 100:
        failures.append("only %d/100 parallel clients succeeded" % ok)
    if not alive:
        failures.append("psud exited")
    for failure in failures:
        print("FAIL:", failure)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
