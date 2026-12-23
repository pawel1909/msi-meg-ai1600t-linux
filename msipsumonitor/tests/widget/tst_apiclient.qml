import QtQuick
import QtTest

import "../../packaging/plasma/io.github.pawel.msipsumonitor.power/contents/ui/ApiClient.js" as Api

// Widget logic tests: parsing psud responses, the six states,
// configuration, formatting. Run: sh msipsumonitor/tests/widget/run.sh
TestCase {
    name: "ApiClient"

    function ok(obj) { return {status: 200, text: JSON.stringify(obj), failed: false} }
    function http(status, obj) { return {status: status, text: obj ? JSON.stringify(obj) : "", failed: false} }
    function net() { return {status: 0, text: "", failed: true} }

    function telemetry(extra) {
        const t = {timestamp_utc: 1788463200, total_power_w: 412.4, efficiency_percent: 92.1,
                   temperature_c: 41.5,
                   rails: {"12v": {voltage_v: 12.08, current_a: 31.2},
                           "5v": {voltage_v: 4.98, current_a: 2.0},
                           "3v3": {voltage_v: 3.33, current_a: 1.1}},
                   fan_rpm: 620, quality: 0}
        for (const k in extra) t[k] = extra[k]
        return t
    }
    function latest(tExtra, top) {
        const o = {connected: true, telemetry: telemetry(tExtra || {}), source: "hardware", age_seconds: 0}
        for (const k in top) o[k] = top[k]
        return o
    }
    function health(statusName, extra) {
        const h = {status: statusName, reasons: [], source: "hardware", connected: statusName !== "disconnected",
                   last_sample: {timestamp_utc: 1788463200, age_seconds: 0, quality: 0, stale: false},
                   stale_after_seconds: 5, last_error: null, reconnect_in_seconds: null,
                   database: {api_connection: "open", last_flush_ok: true}}
        for (const k in extra) h[k] = extra[k]
        return h
    }
    function classify(latestResp, healthResp, nowUtc, interval) {
        return Api.classify({latest: Api.interpretResponse(latestResp),
                             health: healthResp === null ? null : Api.interpretResponse(healthResp),
                             nowUtc: nowUtc === undefined ? 1788463200 : nowUtc,
                             intervalSeconds: interval || 1})
    }

    // ------------------------------------------------------------- stany
    function test_state_unknown_before_first_response() {
        compare(Api.classify(null).state, Api.STATE_UNKNOWN)
    }

    function test_state_ok() {
        const r = classify(ok(latest()), ok(health("ok")))
        compare(r.state, Api.STATE_OK)
        compare(r.reason, "")
        verify(r.showValues)
        compare(r.latest.values.power, 412.4)
        compare(r.latest.values.v12, 12.08)
        fuzzyCompare(r.latest.values.inputPower, 412.4 * 100 / 92.1, 1e-9)
    }

    function test_state_no_service() {
        const r = classify(net(), net())
        compare(r.state, Api.STATE_NO_SERVICE)
        compare(r.reason, "unreachable")
        verify(!r.showValues)
    }

    function test_state_disconnected_latest() {
        const r = classify(ok({connected: false, telemetry: null, source: "hardware", age_seconds: null}),
                           ok(health("disconnected", {last_error: {code: -4, name: "PSU_ERR_NOT_FOUND"}})))
        compare(r.state, Api.STATE_DISCONNECTED)
        compare(r.detail, "PSU_ERR_NOT_FOUND")
        verify(!r.showValues)
    }

    function test_state_disconnected_from_health_only() {
        const r = classify(ok(latest()), ok(health("disconnected")))
        compare(r.state, Api.STATE_DISCONNECTED)
    }

    function test_state_stale_by_daemon_age() {
        const r = classify(ok(latest({}, {age_seconds: 40})), ok(health("degraded")))
        compare(r.state, Api.STATE_STALE)
        compare(r.reason, "old_sample")
        compare(r.ageSeconds, 40)
        verify(r.showValues)
    }

    function test_stale_threshold_includes_poll_interval() {
        // stale_after 5 s + interval 10 s: 14 s is not "stale" yet
        compare(classify(ok(latest({}, {age_seconds: 14})), ok(health("ok")), undefined, 10).state, Api.STATE_OK)
        compare(classify(ok(latest({}, {age_seconds: 16})), ok(health("ok")), undefined, 10).state, Api.STATE_STALE)
    }

    function test_state_stale_no_sample_yet() {
        const r = classify(ok({connected: true, telemetry: null, source: "hardware", age_seconds: null}),
                           ok(health("degraded")))
        compare(r.state, Api.STATE_STALE)
        compare(r.reason, "no_sample")
        verify(!r.showValues)
    }

    function test_state_warning_hard_quality() {
        const r = classify(ok(latest({quality: 0x0001 | (1 << 8)})), ok(health("degraded")))
        compare(r.state, Api.STATE_WARNING)
        compare(r.reason, "bad_quality")
        verify(r.showValues)
    }

    function test_state_warning_degraded() {
        const r = classify(ok(latest()), ok(health("degraded", {reasons: ["something"]})))
        compare(r.state, Api.STATE_WARNING)
        compare(r.reason, "degraded")
        compare(r.detail, "something")
    }

    function test_implausible_is_ok_with_note() {
        const r = classify(ok(latest({quality: 0x0004 | (1 << 20)})), ok(health("ok")))
        compare(r.state, Api.STATE_OK)
        compare(r.reason, "implausible")
    }

    function test_state_error_database() {
        const r = classify(ok(latest()), ok(health("error", {database: {api_connection: "unavailable"}})))
        compare(r.state, Api.STATE_ERROR)
        compare(r.reason, "database")
        verify(r.showValues)
    }

    function test_state_error_http_variants() {
        compare(classify(http(403, {error: "host not allowed"}), null).reason, "host_forbidden")
        compare(classify(http(403, {error: "host not allowed"}), null).detail, "HTTP 403: host not allowed")
        compare(classify(http(503, {error: "server busy"}), null).reason, "busy")
        compare(classify(http(404, null), null).reason, "not_psud")
        compare(classify(http(500, null), null).state, Api.STATE_ERROR)
    }

    function test_state_error_bad_json() {
        const r = Api.classify({latest: Api.interpretResponse({status: 200, text: "{not json", failed: false}),
                                health: null, nowUtc: 0, intervalSeconds: 1})
        compare(r.state, Api.STATE_ERROR)
        compare(r.reason, "bad_response")
        const r2 = classify(ok({hello: 1}), null)
        compare(r2.reason, "bad_response")
    }

    function test_old_psud_without_health_and_age() {
        // psud 1.2.0: no age_seconds, /health = 404 -> age from the client clock
        const l = {connected: true, telemetry: telemetry({})}
        delete l.telemetry.quality
        compare(classify(ok(l), http(404, {error: "not found"}), 1788463202).state, Api.STATE_OK)
        const r = classify(ok(l), null, 1788463200 + 60)
        compare(r.state, Api.STATE_STALE)
        compare(r.ageSeconds, 60)
    }

    function test_health_garbage_is_ignored() {
        compare(classify(ok(latest()), ok({status: "weird"})).state, Api.STATE_OK)
        compare(classify(ok(latest()), {status: 200, text: "<html>", failed: false}).state, Api.STATE_OK)
    }

    function test_invalid_power_means_no_sample() {
        compare(classify(ok(latest({total_power_w: null})), ok(health("ok"))).reason, "no_sample")
        compare(classify(ok(latest({total_power_w: -3})), ok(health("ok"))).reason, "no_sample")
        compare(classify(ok(latest({total_power_w: "abc"})), ok(health("ok"))).reason, "no_sample")
    }

    function test_six_states_distinguishable_without_colour() {
        verify(Api.STATES.length === 6)
        const icons = []
        for (let i = 0; i < Api.STATES.length; ++i) {
            const s = Api.STATES[i]
            if (s === Api.STATE_OK)
                continue
            verify(Api.STATE_ICONS[s].length > 0, s)
            verify(icons.indexOf(Api.STATE_ICONS[s]) < 0, "unique icon " + s)
            icons.push(Api.STATE_ICONS[s])
        }
    }

    // ---------------------------------------------------------- konfiguracja
    function test_normalize_base_url() {
        compare(Api.normalizeBaseUrl("").url, "http://127.0.0.1:9187")
        compare(Api.normalizeBaseUrl("  http://127.0.0.1:9187/ ").url, "http://127.0.0.1:9187")
        compare(Api.normalizeBaseUrl("http://localhost:9000/api/v1/telemetry/latest").url, "http://localhost:9000")
        verify(Api.normalizeBaseUrl("http://[::1]:9187").ok)
        verify(Api.normalizeBaseUrl("http://[::1]:9187").loopback)
        verify(!Api.normalizeBaseUrl("http://192.168.1.5:9187").loopback)
        verify(Api.normalizeBaseUrl("http://192.168.1.5:9187").ok)
        verify(!Api.normalizeBaseUrl("https://127.0.0.1:9187").ok)
        verify(!Api.normalizeBaseUrl("http://user:pw@127.0.0.1:9187").ok)
        verify(!Api.normalizeBaseUrl("http://127.0.0.1:99999").ok)
        verify(!Api.normalizeBaseUrl("file:///etc/passwd").ok)
        compare(Api.normalizeBaseUrl("javascript:alert(1)").url, "http://127.0.0.1:9187")
        compare(Api.endpoint("http://127.0.0.1:9187/", "health"), "http://127.0.0.1:9187/api/v1/health")
    }

    function test_clamp_interval() {
        compare(Api.clampInterval(0), 1)
        compare(Api.clampInterval(5), 5)
        compare(Api.clampInterval(99), 10)
        compare(Api.clampInterval("x"), 1)
    }

    function test_sanitize_fields() {
        compare(Api.sanitizeFields(["fan", "bogus", "fan", "power"]), ["fan", "power"])
        compare(Api.sanitizeFields([]), Api.DEFAULT_FULL_PARAMETERS)
        compare(Api.sanitizeFields(undefined), Api.DEFAULT_FULL_PARAMETERS)
        verify(Api.isParameter("energyToday"))
        verify(!Api.isParameter("x"))
    }

    // ---------------------------------------------------------- formatting
    function test_format_power_like_104() {
        compare(Api.formatParameter("power", {power: 72.44}, "."), "72.4 W")
        compare(Api.formatParameter("power", {power: 118.4}, "."), "118 W")
        compare(Api.formatParameter("power", {power: NaN}, "."), "-- W")
        compare(Api.formatParameter("power", {}, "."), "-- W")
    }

    function test_format_locale_and_units() {
        compare(Api.formatParameter("temperature", {temperature: 41.53}, ","), "41,5 °C")
        compare(Api.formatParameter("v12", {v12: 12.081}, ","), "12,08 V")
        compare(Api.formatParameter("fan", {fan: 620.4}, ","), "620 RPM")
        compare(Api.formatParameter("energyToday", {energyToday: 2.314}, ","), "2,31 kWh")
        compare(Api.formatNumber(-0.01, 1, "."), "0.0")
        compare(Api.formatParameter("nope", {}, "."), "--")
    }

    function test_parse_energy() {
        const e = Api.parseEnergy({energy: {valid: true, reported_energy_kwh: 2.0,
                                            estimated_input_energy_kwh: 2.2, input_coverage_seconds: 100}})
        compare(e.kwh, 2.2); verify(e.input)
        const r = Api.parseEnergy({energy: {valid: true, reported_energy_kwh: 2.0,
                                            estimated_input_energy_kwh: 0, input_coverage_seconds: 0}})
        compare(r.kwh, 2.0); verify(!r.input)
        verify(isNaN(Api.parseEnergy({energy: {valid: false}}).kwh))
        verify(isNaN(Api.parseEnergy(null).kwh))
    }

    function test_parse_version() {
        const v = Api.parseVersion({daemon: "1.4.0", api: {path: "/api/v1", revision: 3}})
        verify(v.valid); compare(v.revision, 3); compare(v.daemon, "1.4.0")
        verify(!Api.parseVersion({}).valid)
    }

    function test_age_parts() {
        compare(Api.ageParts(0.3).key, "now")
        compare(Api.ageParts(5).n, 5)
        compare(Api.ageParts(300).key, "minutes")
        compare(Api.ageParts(300).n, 5)
        compare(Api.ageParts(10000).key, "hours")
        compare(Api.ageParts(NaN).key, "unknown")
    }

    function test_resume_gap() {
        verify(!Api.isResumeGap(0, 100000, 1))
        verify(!Api.isResumeGap(100000, 101000, 1))
        verify(!Api.isResumeGap(100000, 110000, 1))
        verify(Api.isResumeGap(100000, 200000, 1))
        verify(!Api.isResumeGap(100000, 130000, 10))
        verify(Api.isResumeGap(100000, 130001, 10))
    }
}
