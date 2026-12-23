"""/api/v1/analytics/... compared with an independent computation in Python.

Usage: python3 -I test_analytics.py BUILD_DIR

Temporary databases, test ports 19461-19469. No USB, no /var/lib/psud,
without a running service. psud in "hardware" mode without a PSU is used
only as an API server on a database with synthetic data (3 days x 1 Hz).
Python computes everything itself from the telemetry table (also 1 min and 1 h
buckets), so the test checks both the analytics and what they stand on. The
data is synthetic; this is NOT a hardware test.
"""
import math
import os
import random
import sqlite3
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import psudtest as T  # noqa: E402

BUILD = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build")
PSUD = os.path.join(BUILD, "psud")
PORT = 19461

FIELDS = ["total_power_w", "efficiency_percent", "temperature_c", "voltage_12v",
          "current_12v", "voltage_5v", "current_5v", "voltage_3v3", "current_3v3",
          "fan_rpm"]
P, EFF, TEMP, V12, I12, V5, I5, V33, I33, FAN = range(10)
RAILS = [("12v", V12, I12, 12.0, 11.4, 12.6), ("5v", V5, I5, 5.0, 4.75, 5.25),
         ("3v3", V33, I33, 3.3, 3.135, 3.465)]
RATED = 1600.0
LOAD_BOUNDS = [0, 10, 20, 50, 80, 100, math.inf]
END = 1765000799            # end of the data (UTC), arbitrary
DAYS = 3
GAP = (END - 30 * 3600, END - 30 * 3600 + 900)   # 15 min without data
STATE = {}


# ---------------------------------------------------------------- data

def make_database(path):
    """psud creates the schema (v3), Python inserts data, psud aggregates."""
    with T.Psud(PSUD, PORT + 8, database=path).wait_ready():
        pass
    rng = random.Random(20261213)
    rows = []
    level = 300.0
    start = END - DAYS * 86400 + 1
    for index, t in enumerate(range(start, END + 1)):
        if GAP[0] <= t < GAP[1]:
            continue
        if t % 600 == 0:
            level = rng.choice([80.0, 300.0, 650.0, 1100.0, 1700.0])
        power = level + rng.uniform(-20, 20)
        quality = 0
        if index % 331 == 0:
            quality, power = 1, 5000.0          # flaga twarda: pomijana
        elif index % 97 == 0:
            quality = 4                         # warning: counted
        v12 = 11.35 if index % 503 == 0 else 12.0 + rng.uniform(-0.05, 0.05)
        rows.append((t, power, 85.0 + 7.0 * min(max(power, 0), 800) / 800 + rng.uniform(-0.5, 0.5),
                     30.0 + power / 60.0 + rng.uniform(-1, 1), v12, power / 12.0,
                     5.0 + rng.uniform(-0.03, 0.03), 2.0 + rng.uniform(0, 1),
                     3.3 + rng.uniform(-0.02, 0.02), 1.0 + rng.uniform(0, 0.5),
                     0.0 if power < 400 else 500.0 + power / 2.0, quality))
    connection = sqlite3.connect(path)
    connection.executemany(
        "INSERT INTO telemetry(timestamp_utc,total_power_w,efficiency_percent,"
        "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,voltage_3v3,"
        "current_3v3,fan_rpm,quality) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", rows)
    connection.commit()
    connection.close()
    return rows


def prepared():
    if "db" in STATE:
        return STATE
    path = os.path.join(T.tempfile.mkdtemp(prefix="psud-f4-"), "telemetry.db")
    STATE["rows"] = make_database(path)
    STATE["db"] = path
    return STATE


# ------------------------------------------------- independent computation

class Row:
    __slots__ = ("t", "w", "avg", "min", "max")

    def __init__(self, t, w, avg, low, high):
        self.t, self.w, self.avg, self.min, self.max = t, w, avg, low, high


def source_rows(all_rows, source, start, end):
    """Source rows as in analytics.c, but from raw data in Python."""
    if source == "raw":
        return [Row(r[0], 1, list(r[1:11]), list(r[1:11]), list(r[1:11]))
                for r in all_rows if start <= r[0] <= end and (r[11] & 11) == 0]
    bucket = 60 if source == "1m" else 3600
    lower = start - start % bucket
    buckets = {}
    for r in all_rows:
        b = r[0] - r[0] % bucket
        if not (lower <= b <= end) or (r[11] & 11) != 0:
            continue
        entry = buckets.setdefault(b, [0, [0.0] * 10, [math.inf] * 10, [-math.inf] * 10])
        entry[0] += 1
        for f in range(10):
            v = r[1 + f]
            entry[1][f] += v
            entry[2][f] = min(entry[2][f], v)
            entry[3][f] = max(entry[3][f], v)
    return [Row(b, e[0], [s / e[0] for s in e[1]], e[2], e[3])
            for b, e in sorted(buckets.items())]


def counts(all_rows, start, end, source):
    if source != "raw":
        bucket = 60 if source == "1m" else 3600
        start -= start % bucket
        selected = [r for r in all_rows if start <= r[0] - r[0] % bucket <= end]
    else:
        selected = [r for r in all_rows if start <= r[0] <= end]
    flagged = sum(1 for r in selected if r[11] & 11)
    return len(selected), flagged


def wmean(pairs):
    total = sum(w for _, w in pairs)
    return sum(v * w for v, w in pairs) / total if total else None


def wstd(pairs):
    m = wmean(pairs)
    if m is None:
        return None
    total = sum(w for _, w in pairs)
    return math.sqrt(sum(w * (v - m) ** 2 for v, w in pairs) / total)


def wpercentile(pairs, percent):
    ordered = sorted(pairs)
    total = sum(w for _, w in ordered)
    if not ordered or total <= 0:
        return None
    target = percent / 100.0 * total
    cumulative = 0.0
    for value, weight in ordered:
        cumulative += weight
        if cumulative >= target - total * 1e-12:
            return value
    return ordered[-1][0]


def pearson(xs, ys, ws):
    total = sum(ws)
    mx = sum(x * w for x, w in zip(xs, ws)) / total
    my = sum(y * w for y, w in zip(ys, ws)) / total
    cxy = sum(w * (x - mx) * (y - my) for x, y, w in zip(xs, ys, ws))
    cxx = sum(w * (x - mx) ** 2 for x, w in zip(xs, ws))
    cyy = sum(w * (y - my) ** 2 for y, w in zip(ys, ws))
    return cxy / math.sqrt(cxx * cyy)


def bin_index(power, bin_w):
    if power <= 0:
        return 0
    return min(int(math.floor(power / bin_w)), 128)


def load_index(power):
    load = power / RATED * 100.0
    for index in range(5, 0, -1):
        if load >= LOAD_BOUNDS[index]:
            return index
    return 0


def close(api, expected, what, rel=2e-5, absolute=1e-4):
    if expected is None or api is None:
        T.check(api is None and expected is None, "%s: api=%r python=%r" % (what, api, expected))
        return
    T.check(math.isclose(api, expected, rel_tol=rel, abs_tol=absolute),
            "%s: api=%r python=%r" % (what, api, expected))


def analytics(port, name, **params):
    query = "&".join("%s=%s" % item for item in params.items())
    return T.get_json(port, "/api/v1/analytics/%s?%s" % (name, query), timeout=30)


# ------------------------------------------------------------------ tests

def check_profile_endpoints(port, rows, source, start, end):
    expected_rows = source_rows(rows, source, start, end)
    samples, flagged = counts(rows, start, end, source)
    valid = samples - flagged
    params = dict(source_params(source), **{"from": start, "to": end})

    lp = analytics(port, "load-profile", **params)
    T.check(lp["resolution"] == source and lp["aggregates_complete"] is True, lp["resolution"])
    T.check((lp["samples"], lp["flagged_samples"], lp["valid_samples"]) ==
            (samples, flagged, valid), (lp["samples"], samples, flagged))
    power = [(r.avg[P], r.w) for r in expected_rows]
    close(lp["power_w"]["avg"], wmean(power), source + " power avg")
    close(lp["power_w"]["stddev"], wstd(power), source + " power stddev")
    T.check(lp["power_w"]["min"] == round_api(min(r.min[P] for r in expected_rows)), "min")
    T.check(lp["power_w"]["max"] == round_api(max(r.max[P] for r in expected_rows)), "max")
    for p in (50, 95, 99):
        close(lp["power_w"]["p%d" % p], wpercentile(power, p), "%s P%d" % (source, p))
    histogram = {}
    ranges = [0] * 6
    for r in expected_rows:
        histogram[bin_index(r.avg[P], 50)] = histogram.get(bin_index(r.avg[P], 50), 0) + r.w
        ranges[load_index(r.avg[P])] += r.w
    T.check(len(lp["histogram"]) == max(histogram) + 1, "histogram length")
    for index, entry in enumerate(lp["histogram"]):
        T.check(entry["from_w"] == index * 50 and entry["samples"] == histogram.get(index, 0),
                "%s bin %d: %r vs %r" % (source, index, entry, histogram.get(index, 0)))
    T.check(sum(e["samples"] for e in lp["histogram"]) == valid, "histogram total")
    T.check([e["samples"] for e in lp["load_ranges"]] == ranges,
            "%s load ranges %r vs %r" % (source, [e["samples"] for e in lp["load_ranges"]], ranges))
    close(lp["coverage_percent"], min(100.0, valid * 100.0 / (end - start + 1)), "coverage")

    th = analytics(port, "thermal", points=100, **params)
    ws = [r.w for r in expected_rows]
    close(th["correlation"]["power_temperature"],
          pearson([r.avg[P] for r in expected_rows], [r.avg[TEMP] for r in expected_rows], ws),
          source + " corr temp")
    close(th["correlation"]["power_fan"],
          pearson([r.avg[P] for r in expected_rows], [r.avg[FAN] for r in expected_rows], ws),
          source + " corr fan")
    for entry in th["bins"]:
        members = [r for r in expected_rows if bin_index(r.avg[P], 50) * 50 == entry["from_w"]]
        T.check(entry["samples"] == sum(r.w for r in members), "thermal bin samples")
        close(entry["temperature_c"]["avg"], wmean([(r.avg[TEMP], r.w) for r in members]),
              "thermal bin temp")
        close(entry["fan_rpm"]["max"], max(r.max[FAN] for r in members), "thermal bin fan max")
    T.check(len(th["scatter"]["points"]) == min(100, len(expected_rows)), "scatter size")
    T.check(th["scatter"]["available"] == len(expected_rows), "scatter available")

    ef = analytics(port, "efficiency", **params)
    close(ef["efficiency_percent"]["avg"], wmean([(r.avg[EFF], r.w) for r in expected_rows]),
          source + " eff avg")
    inputs = [(r.avg[P] / (r.avg[EFF] / 100.0), r.w) for r in expected_rows if r.avg[EFF] > 0]
    close(ef["input_power_estimated_w_avg"], wmean(inputs), source + " input est")
    close(ef["losses_estimated_w_avg"],
          wmean([(r.avg[P] / (r.avg[EFF] / 100.0) - r.avg[P], r.w) for r in expected_rows]),
          source + " losses est")
    for entry in ef["load_ranges"]:
        index = LOAD_BOUNDS.index(entry["from_percent"])
        members = [(r.avg[EFF], r.w) for r in expected_rows if load_index(r.avg[P]) == index]
        close(entry["efficiency_percent"]["avg"], wmean(members) if members else None,
              "eff range %d" % index)

    rl = analytics(port, "rails", **params)
    for entry, (name, vf, cf, nominal, low, high) in zip(rl["rails"], RAILS):
        T.check(entry["name"] == name, entry["name"])
        voltage = [(r.avg[vf], r.w) for r in expected_rows]
        close(entry["voltage_v"]["avg"], wmean(voltage), name + " avg")
        close(entry["voltage_v"]["stddev"], wstd(voltage), name + " stddev", rel=1e-4, absolute=1e-6)
        close(entry["current_a"]["avg"], wmean([(r.avg[cf], r.w) for r in expected_rows]),
              name + " current")
        vmin = min(r.min[vf] for r in expected_rows)
        vmax = max(r.max[vf] for r in expected_rows)
        close(entry["deviation_percent"]["min"], (vmin - nominal) / nominal * 100, name + " dev min")
        close(entry["deviation_percent"]["max"], (vmax - nominal) / nominal * 100, name + " dev max")
        T.check(entry["within_atx_band"] == (vmin >= low and vmax <= high), name + " band")
        outside = sum(r.w for r in expected_rows if r.min[vf] < low or r.max[vf] > high)
        close(entry["outside_band_percent"], outside * 100.0 / valid, name + " outside")
    return lp


def round_api(value):
    return float("%.6g" % value)


def source_params(source):
    return {"resolution": source}


def test_profile_endpoints_match_python():
    s = prepared()
    with T.Psud(PSUD, PORT, database=s["db"], sample_ms=1000).wait_ready():
        T.check(wait_storage_complete(PORT), "aggregates complete")
        # raw: 6 h with a 15 min gap in the middle; 1m and 1h: all 3 days.
        check_profile_endpoints(PORT, s["rows"], "raw", GAP[0] - 3 * 3600, GAP[0] + 3 * 3600)
        lp = check_profile_endpoints(PORT, s["rows"], "1m", END - DAYS * 86400 + 1, END)
        T.check(lp["distribution"] == "bucket_means", lp["distribution"])
        check_profile_endpoints(PORT, s["rows"], "1h", END - DAYS * 86400 + 1, END)


def wait_storage_complete(port):
    deadline = time.monotonic() + 120
    while time.monotonic() < deadline:
        info = T.get_json(port, "/api/v1/storage")
        if info["aggregates"]["complete"]:
            return True
        time.sleep(0.2)
    return False


def dynamics_python(rows, start, end):
    valid = [(r[0], r[1]) for r in rows if start <= r[0] <= end and (r[11] & 11) == 0]
    result = []
    for window in (1, 10, 60):
        tolerance = 1 if window < 10 else window // 10
        pivot = 0
        deltas = []
        rise = fall = None
        for i in range(1, len(valid)):
            limit = valid[i][0] - window
            while pivot + 1 < i and valid[pivot + 1][0] <= limit:
                pivot += 1
            if valid[pivot][0] > limit or valid[i][0] - valid[pivot][0] > window + tolerance:
                continue
            delta = valid[i][1] - valid[pivot][1]
            if rise is None or delta > rise[0]:
                rise = (delta, valid[i][0])
            if fall is None or delta < fall[0]:
                fall = (delta, valid[i][0])
            deltas.append(abs(delta))
        result.append((window, len(deltas), rise, fall,
                       [wpercentile([(d, 1) for d in deltas], p) for p in (50, 95, 99)]))
    return result


def test_dynamics_matches_python():
    s = prepared()
    start, end = GAP[0] - 6 * 3600, GAP[0] + 6 * 3600
    with T.Psud(PSUD, PORT + 1, database=s["db"], sample_ms=1000).wait_ready():
        data = analytics(PORT + 1, "dynamics", **{"from": start, "to": end})
        T.check(data["resolution"] == "raw", data["resolution"])
        for entry, (window, pairs, rise, fall, percentiles) in zip(
                data["windows"], dynamics_python(s["rows"], start, end)):
            T.check(entry["window_s"] == window and entry["pairs"] == pairs,
                    "window %d pairs %d vs %d" % (window, entry["pairs"], pairs))
            close(entry["max_rise_w"], rise[0], "rise %d" % window)
            T.check(entry["max_rise_at"] == rise[1], "rise time %d" % window)
            close(entry["max_fall_w"], fall[0], "fall %d" % window)
            T.check(entry["max_fall_at"] == fall[1], "fall time %d" % window)
            for value, name in zip(percentiles, ("p50", "p95", "p99")):
                close(entry["abs_change_w"][name], value, "window %d %s" % (window, name))
        # The 15 min gap: no 1 s pair crosses it.
        T.check(data["windows"][0]["pairs"] < data["valid_samples"] - 1, "gap pairs")
        bad = T.http_get(PORT + 1, "/api/v1/analytics/dynamics?resolution=1h")[0]
        T.check(bad == 400, "dynamics 1h -> %d" % bad)


def test_compare_matches_python():
    s = prepared()
    a = (END - 86400 + 1, END)
    b = (END - 2 * 86400 + 1, END - 86400)
    with T.Psud(PSUD, PORT + 2, database=s["db"], sample_ms=1000).wait_ready():
        T.check(wait_storage_complete(PORT + 2), "aggregates complete")
        data = analytics(PORT + 2, "compare", a_from=a[0], a_to=a[1], b_from=b[0], b_to=b[1])
        T.check(data["preset"] == "custom" and data["resolution"] == "raw", data["resolution"])
        values = {}
        for name, period in (("a", a), ("b", b)):
            rows = source_rows(s["rows"], "raw", *period)
            power = [(r.avg[P], 1) for r in rows]
            metrics = data[name]["metrics"]
            close(metrics["power_w_avg"], wmean(power), name + " avg")
            close(metrics["power_w_p95"], wpercentile(power, 95), name + " p95")
            close(metrics["energy_wh_from_samples"], sum(v for v, _ in power) / 3600.0,
                  name + " energy")
            close(metrics["temperature_c_max"], max(r.max[TEMP] for r in rows), name + " tmax")
            close(metrics["load_over_100_percent"],
                  sum(1 for r in rows if load_index(r.avg[P]) == 5) * 100.0 / len(rows),
                  name + " >100%")
            values[name] = metrics
        for key in ("power_w_avg", "energy_wh_from_samples", "voltage_12v_min"):
            close(data["delta"][key], values["a"][key] - values["b"][key], "delta " + key,
                  rel=1e-4, absolute=1e-3)
        # The same compared period through 1 min aggregates: identical means.
        minute = analytics(PORT + 2, "compare", a_from=a[0], a_to=a[1], b_from=b[0],
                           b_to=b[1], resolution="1m")
        close(minute["a"]["metrics"]["power_w_avg"], values["a"]["power_w_avg"], "1m avg",
              rel=1e-5)


def test_cache_and_existing_endpoints():
    s = prepared()
    with T.Psud(PSUD, PORT + 3, database=s["db"], sample_ms=1000).wait_ready():
        target = "/api/v1/analytics/load-profile?from=%d&to=%d" % (END - 86400, END)
        first = T.get_json(PORT + 3, target)
        second = T.get_json(PORT + 3, target)
        T.check(first["cached"] is False and second["cached"] is True, "cache flags")
        first.pop("cached")
        second.pop("cached")
        T.check(first == second, "cached body differs")
        version = T.get_json(PORT + 3, "/api/v1/version")
        T.check(version["api"]["revision"] >= 5, version["api"])  # analytics since revision 5
        aggregate = T.get_json(PORT + 3, "/api/v1/telemetry/aggregate?from=%d&to=%d"
                               % (END - 86400, END))
        T.check(aggregate["resolution"] == "1m", aggregate["resolution"])
        # Analytics do not block the API for long: /health during a series of queries.
        status, _, _, elapsed = T.http_get(PORT + 3, "/api/v1/health")
        T.check(status == 200 and elapsed < 1.0, "health %d %.3f" % (status, elapsed))


def year_database(path):
    """A year of aggregates (1 min and 1 h) inserted directly; empty telemetry."""
    with T.Psud(PSUD, PORT + 8, database=path).wait_ready():
        pass
    rng = random.Random(4)
    end = END - END % 3600
    start = end - 365 * 86400
    connection = sqlite3.connect(path)
    columns = ",".join("%s_min,%s_sum,%s_max" % (f, f, f) for f in FIELDS)
    placeholders = ",".join("?" * (4 + 30))
    for table, step in (("agg_minute", 60), ("agg_hour", 3600)):
        rows = []
        for bucket in range(start, end, step):
            n = step
            values = []
            power = rng.uniform(50, 1500)
            for f in range(10):
                base = [power, 90.0, 40.0, 12.0, power / 12, 5.0, 2.0, 3.3, 1.0, 800.0][f]
                values += [base * 0.95, base * n, base * 1.05]
            rows.append([bucket, n, 0, 0] + values)
        connection.executemany("INSERT INTO %s(bucket_start_utc,sample_count,flagged_count,"
                               "warning_count,%s) VALUES(%s)" % (table, columns, placeholders),
                               rows)
    # The last 7 days also as raw 1 Hz samples (the longest raw range).
    raw = []
    for t in range(end - 7 * 86400, end):
        power = 300.0 + (t % 600)
        raw.append((t, power, 90.0, 40.0, 12.0, power / 12, 5.0, 2.0, 3.3, 1.0, 800.0, 0))
    connection.executemany(
        "INSERT INTO telemetry(timestamp_utc,total_power_w,efficiency_percent,"
        "temperature_c,voltage_12v,current_12v,voltage_5v,current_5v,voltage_3v3,"
        "current_3v3,fan_rpm,quality) VALUES(?,?,?,?,?,?,?,?,?,?,?,?)", raw)
    connection.commit()
    connection.close()
    return start, end - 1


def test_performance_one_year_of_aggregates():
    path = os.path.join(T.tempfile.mkdtemp(prefix="psud-f4-year-"), "telemetry.db")
    start, end = year_database(path)
    timings = {}
    with T.Psud(PSUD, PORT + 4, database=path, sample_ms=1000).wait_ready():
        T.check(wait_storage_complete(PORT + 4), "aggregates complete")
        for name, params in (
                ("dynamics 7 days (raw)", "RAW"),
                ("load-profile 7 days (raw)", "RAW&resolution=raw"),
                ("load-profile 1 rok (auto=1h)", ""),
                ("thermal 1 rok (auto=1h)", ""),
                ("rails 1 rok (auto=1h)", ""),
                ("efficiency 1 rok (auto=1h)", ""),
                ("load-profile 1 rok (1m)", "&resolution=1m"),
                ("compare 2 x 30 days (1m)", None)):
            endpoint = name.split()[0]
            if params is not None and params.startswith("RAW"):
                target = "/api/v1/analytics/%s?from=%d&to=%d%s" % (
                    endpoint, end - 7 * 86400 + 1, end, params[3:])
            elif params is None:
                target = ("/api/v1/analytics/compare?a_from=%d&a_to=%d&b_from=%d&b_to=%d"
                          % (end - 30 * 86400 + 1, end, end - 60 * 86400 + 1, end - 30 * 86400))
            else:
                target = "/api/v1/analytics/%s?from=%d&to=%d%s" % (endpoint, start, end, params)
            status, _, body, elapsed = T.http_get(PORT + 4, target, timeout=30)
            T.check(status == 200, "%s: %d %r" % (name, status, body[:200]))
            T.check(b'"cached":false' in body, name + " should not be cached")
            timings[name] = elapsed
    for name, elapsed in timings.items():
        print("    %-32s %6.0f ms" % (name, elapsed * 1000))
    for name in [n for n in timings if "auto=1h" in n]:
        T.check(timings[name] < 0.3, "%s: %.0f ms >= 300 ms" % (name, timings[name] * 1000))


if __name__ == "__main__":
    if not os.access(PSUD, os.X_OK):
        print("missing %s" % PSUD)
        sys.exit(1)
    sys.exit(T.run([test_profile_endpoints_match_python, test_dynamics_matches_python,
                    test_compare_matches_python, test_cache_and_existing_endpoints,
                    test_performance_one_year_of_aggregates]))
