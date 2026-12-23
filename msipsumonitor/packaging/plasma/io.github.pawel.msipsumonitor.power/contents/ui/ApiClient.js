.pragma library

// Widget logic independent of Plasma: parsing psud responses,
// state classification, parameter catalogue and formatting.
// The file is plain ECMAScript (no Qt, no i18n), so it can be tested
// in qmltestrunner and in node (tests/widget/). User-visible texts are made
// in QML from the keys returned here.

var VERSION = "2.1.0"

var DEFAULT_BASE_URL = "http://127.0.0.1:9187"
var DEFAULT_STALE_AFTER_SECONDS = 5
var MIN_INTERVAL_SECONDS = 1
var MAX_INTERVAL_SECONDS = 10

// Mask of hard quality errors (psu.h: OUT_OF_RANGE | NON_FINITE | PROTOCOL_ERROR).
var QUALITY_HARD_MASK = 0x0001 | 0x0002 | 0x0008
var QUALITY_IMPLAUSIBLE = 0x0004

// The six widget states. Order = severity (higher index = worse).
var STATE_OK = "ok"
var STATE_WARNING = "warning"
var STATE_STALE = "stale"
var STATE_DISCONNECTED = "disconnected"
var STATE_ERROR = "error"
var STATE_NO_SERVICE = "no_service"
// Transitional state before the first response (not one of the six).
var STATE_UNKNOWN = "unknown"

var STATES = [STATE_OK, STATE_WARNING, STATE_STALE, STATE_DISCONNECTED,
              STATE_ERROR, STATE_NO_SERVICE]

// Theme icons (Breeze) - every state has a different shape, so states can
// be told apart without colour. fallback for themes lacking an icon.
var STATE_ICONS = {
    "ok": "",
    "warning": "dialog-warning",
    "stale": "chronometer",
    "disconnected": "network-disconnect",
    "error": "dialog-error",
    "no_service": "process-stop",
    "unknown": "view-refresh"
}

// Short text marker (used next to the icon in the tooltip and as a
// fallback when the theme has no icon). Characters from the basic font range.
var STATE_MARKS = {
    "ok": "",
    "warning": "!",
    "stale": "?",
    "disconnected": "×",   // ×
    "error": "!!",
    "no_service": "–",     // –
    "unknown": "…"         // …
}

// Parameter catalogue. The id is stored in the configuration - do not change it.
// source: "latest" (telemetry/latest), "today" (energy/today), "total" (energy/total).
var PARAMETERS = [
    {id: "power",       unit: "W",   decimals: -1, source: "latest"},
    {id: "efficiency",  unit: "%",   decimals: 1,  source: "latest"},
    {id: "inputPower",  unit: "W",   decimals: -1, source: "latest"},
    {id: "temperature", unit: "°C", decimals: 1, source: "latest"},
    {id: "fan",         unit: "RPM", decimals: 0,  source: "latest"},
    {id: "v12",         unit: "V",   decimals: 2,  source: "latest"},
    {id: "i12",         unit: "A",   decimals: 1,  source: "latest"},
    {id: "v5",          unit: "V",   decimals: 2,  source: "latest"},
    {id: "i5",          unit: "A",   decimals: 1,  source: "latest"},
    {id: "v3v3",        unit: "V",   decimals: 2,  source: "latest"},
    {id: "i3v3",        unit: "A",   decimals: 1,  source: "latest"},
    {id: "energyToday", unit: "kWh", decimals: 2,  source: "today"},
    {id: "energyTotal", unit: "kWh", decimals: 1,  source: "total"}
]

var DEFAULT_COMPACT_PARAMETER = "power"
var DEFAULT_FULL_PARAMETERS = ["power", "efficiency", "temperature", "fan",
                               "v12", "i12", "energyToday", "energyTotal"]

function parameterInfo(id) {
    for (var i = 0; i < PARAMETERS.length; ++i) {
        if (PARAMETERS[i].id === id)
            return PARAMETERS[i]
    }
    return null
}

function isParameter(id) {
    return parameterInfo(id) !== null
}

// ---------------------------------------------------------------- konfiguracja

function clampInterval(seconds) {
    var n = Math.round(Number(seconds))
    if (!isFinite(n))
        return MIN_INTERVAL_SECONDS
    return Math.min(MAX_INTERVAL_SECONDS, Math.max(MIN_INTERVAL_SECONDS, n))
}

// Normalises the API base address. Returns {ok, url, loopback, reason}.
// Only http:// is allowed (the psud API has no TLS), without a path, query
// or credentials. Empty address = default.
function normalizeBaseUrl(text) {
    var s = String(text === undefined || text === null ? "" : text).trim()
    if (s.length === 0)
        s = DEFAULT_BASE_URL
    s = s.replace(/\/+$/, "")
    // The user may have pasted a full endpoint address - cut off /api/v1/...
    s = s.replace(/\/api\/v1(\/.*)?$/, "")
    var m = /^http:\/\/(\[[0-9a-fA-F:.]+\]|[A-Za-z0-9.-]+)(:([0-9]{1,5}))?$/.exec(s)
    if (m === null)
        return {ok: false, url: DEFAULT_BASE_URL, loopback: true, reason: "format"}
    var host = m[1].toLowerCase()
    if (m[3] !== undefined) {
        var port = Number(m[3])
        if (port < 1 || port > 65535)
            return {ok: false, url: DEFAULT_BASE_URL, loopback: true, reason: "port"}
    }
    var loopback = host === "localhost" || host === "[::1]" || /^127\.\d+\.\d+\.\d+$/.test(host)
    return {ok: true, url: s, loopback: loopback, reason: ""}
}

function endpoint(baseUrl, path) {
    return normalizeBaseUrl(baseUrl).url + "/api/v1/" + path
}

// Full view field configuration: list of ids (KConfig StringList)
// -> list of known ids without duplicates; empty = default.
function sanitizeFields(list) {
    var out = []
    if (list && typeof list.length === "number") {
        for (var i = 0; i < list.length; ++i) {
            var id = String(list[i])
            if (isParameter(id) && out.indexOf(id) < 0)
                out.push(id)
        }
    }
    return out.length > 0 ? out : DEFAULT_FULL_PARAMETERS.slice()
}

// ------------------------------------------------------------------- parsing

function num(v) {
    if (v === null || v === undefined || typeof v === "boolean" || v === "")
        return NaN
    var n = Number(v)
    return isFinite(n) ? n : NaN
}

function parseJson(text) {
    if (typeof text !== "string" || text.length === 0)
        return null
    try {
        var v = JSON.parse(text)
        return (v !== null && typeof v === "object") ? v : null
    } catch (e) {
        return null
    }
}

// Result of a single HTTP request: {status, text, failed}
// failed = true: network error / timeout (XHR status 0).
// Returns {kind: "network"|"http"|"json"|"ok", status, data}
function interpretResponse(resp) {
    if (!resp || resp.failed || !resp.status)
        return {kind: "network", status: 0, data: null}
    var data = parseJson(resp.text)
    if (resp.status !== 200)
        return {kind: "http", status: resp.status, data: data}
    if (data === null)
        return {kind: "json", status: resp.status, data: null}
    return {kind: "ok", status: 200, data: data}
}

// telemetry/latest -> {connected, hasSample, values{}, quality, ageSeconds,
//                      timestampUtc, source, valid}
function parseLatest(data) {
    var out = {valid: false, connected: false, hasSample: false, values: {},
               quality: 0, ageSeconds: NaN, timestampUtc: NaN, source: ""}
    if (!data || typeof data !== "object" || typeof data.connected !== "boolean")
        return out
    out.valid = true
    out.connected = data.connected === true
    out.source = typeof data.source === "string" ? data.source : ""
    out.ageSeconds = num(data.age_seconds)
    var t = data.telemetry
    if (!out.connected || t === null || typeof t !== "object")
        return out
    var power = num(t.total_power_w)
    out.timestampUtc = num(t.timestamp_utc)
    out.quality = Math.max(0, Math.floor(num(t.quality) || 0))
    var rails = (t.rails && typeof t.rails === "object") ? t.rails : {}
    function rail(name, key) {
        var r = rails[name]
        return (r && typeof r === "object") ? num(r[key]) : NaN
    }
    var eff = num(t.efficiency_percent)
    var v = {
        power: power >= 0 ? power : NaN,
        efficiency: eff > 0 && eff <= 100 ? eff : NaN,
        temperature: num(t.temperature_c),
        fan: num(t.fan_rpm) >= 0 ? num(t.fan_rpm) : NaN,
        v12: rail("12v", "voltage_v"),
        i12: rail("12v", "current_a"),
        v5: rail("5v", "voltage_v"),
        i5: rail("5v", "current_a"),
        v3v3: rail("3v3", "voltage_v"),
        i3v3: rail("3v3", "current_a")
    }
    v.inputPower = (isFinite(v.power) && isFinite(v.efficiency)) ? v.power * 100 / v.efficiency : NaN
    out.values = v
    out.hasSample = isFinite(power) && power >= 0
    return out
}

// /health -> {valid, status, reasons[], staleAfter, ageSeconds, stale, lastError, reconnectIn,
//             databaseOk, source}
function parseHealth(data) {
    var out = {valid: false, status: "", reasons: [], staleAfter: NaN, ageSeconds: NaN,
               stale: false, lastError: "", reconnectIn: NaN, databaseOk: true, source: ""}
    if (!data || typeof data !== "object" || typeof data.status !== "string")
        return out
    var known = ["ok", "degraded", "disconnected", "error"]
    if (known.indexOf(data.status) < 0)
        return out
    out.valid = true
    out.status = data.status
    if (data.reasons && typeof data.reasons.length === "number") {
        for (var i = 0; i < data.reasons.length && i < 8; ++i)
            out.reasons.push(String(data.reasons[i]).substring(0, 200))
    }
    out.staleAfter = num(data.stale_after_seconds)
    out.source = typeof data.source === "string" ? data.source : ""
    if (data.last_sample && typeof data.last_sample === "object") {
        out.ageSeconds = num(data.last_sample.age_seconds)
        out.stale = data.last_sample.stale === true
    }
    if (data.last_error && typeof data.last_error === "object") {
        var name = typeof data.last_error.name === "string" ? data.last_error.name : ""
        out.lastError = name.substring(0, 64)
    }
    out.reconnectIn = num(data.reconnect_in_seconds)
    if (data.database && typeof data.database === "object") {
        out.databaseOk = data.database.api_connection !== "unavailable"
            && data.database.last_flush_ok !== false
    }
    return out
}

// energy/today or energy/total -> kWh from the grid (when input is covered),
// otherwise the energy reported by the PSU; NaN when missing.
function parseEnergy(data) {
    if (!data || typeof data !== "object" || !data.energy || typeof data.energy !== "object")
        return {kwh: NaN, input: false}
    var e = data.energy
    if (e.valid !== true)
        return {kwh: NaN, input: false}
    var input = num(e.estimated_input_energy_kwh)
    if (num(e.input_coverage_seconds) > 0 && isFinite(input) && input >= 0)
        return {kwh: input, input: true}
    var reported = num(e.reported_energy_kwh)
    return {kwh: reported >= 0 ? reported : NaN, input: false}
}

// /version -> {valid, revision, daemon}
function parseVersion(data) {
    if (!data || typeof data !== "object" || !data.api || typeof data.api !== "object")
        return {valid: false, revision: NaN, daemon: ""}
    return {valid: true, revision: num(data.api.revision),
            daemon: typeof data.daemon === "string" ? data.daemon.substring(0, 32) : ""}
}

// ------------------------------------------------------- events, sessions

// Minimum API revisions (HTTP_API.md): events psud 1.7.0, sessions 1.8.0.
var REVISION_EVENTS = 6
var REVISION_SESSIONS = 7
var SESSION_PROFILES = ["idle", "gaming", "high_load", "benchmark", "custom"]
// Header psud requires for writes (CSRF protection, SESSIONS.md).
var CLIENT_ID = "plasma-widget"

// /events -> {valid, events[], active[]}; active: critical first.
function parseEvents(data) {
    var out = {valid: false, events: [], active: []}
    if (!data || typeof data !== "object" || !Array.isArray(data.events))
        return out
    out.valid = true
    for (var i = 0; i < data.events.length && i < 1000; ++i) {
        var e = data.events[i]
        if (!e || typeof e !== "object" || typeof e.id !== "number" || typeof e.type !== "string")
            continue
        out.events.push(e)
        if (e.active === true)
            out.active.push(e)
    }
    var rank = {critical: 2, warning: 1, info: 0}
    out.active.sort(function(a, b) {
        return (rank[b.level] || 0) - (rank[a.level] || 0) || (b.start_utc || 0) - (a.start_utc || 0)
    })
    return out
}

// /sessions/current -> {valid, active, writable, id, profile, name, startUtc}
function parseSessionCurrent(data) {
    var out = {valid: false, active: false, writable: false, id: 0, profile: "",
               name: "", startUtc: NaN}
    if (!data || typeof data !== "object" || !("session" in data))
        return out
    out.valid = true
    out.writable = data.writable === true
    var s = data.session
    if (s && typeof s === "object" && typeof s.id === "number") {
        out.active = s.active === true
        out.id = s.id
        out.profile = typeof s.profile === "string" ? s.profile.substring(0, 32) : ""
        out.name = typeof s.name === "string" ? s.name.substring(0, 80) : ""
        out.startUtc = num(s.start_utc)
    }
    return out
}

function sessionStartBody(profile) {
    var p = SESSION_PROFILES.indexOf(profile) >= 0 ? profile : "custom"
    return JSON.stringify({profile: p})
}

function sessionStopBody(id) {
    return typeof id === "number" && id > 0 ? JSON.stringify({id: id}) : "{}"
}

// Duration as {key, h, m, s} - QML builds the text.
function durationParts(seconds) {
    if (!isFinite(seconds) || seconds < 0)
        return {key: "unknown", h: 0, m: 0, s: 0}
    var t = Math.floor(seconds)
    var h = Math.floor(t / 3600)
    var m = Math.floor((t % 3600) / 60)
    if (h > 0)
        return {key: "hours", h: h, m: m, s: 0}
    if (m > 0)
        return {key: "minutes", h: 0, m: m, s: t % 60}
    return {key: "seconds", h: 0, m: 0, s: t}
}

// ------------------------------------------------------------------ klasyfikacja

// input:
//   latest:  interpretResponse() result for telemetry/latest
//   health:  interpretResponse() result for /health or null (not requested)
//   nowUtc:  client time in seconds (fallback for an old psud without age_seconds)
//   intervalSeconds: widget polling interval
// Returns {state, reason, detail, latest, health, ageSeconds, showValues}
//   reason: cause key for QML (e.g. "host_forbidden", "no_sample")
//   showValues: whether to show numbers (false = "--")
function classify(input) {
    var res = {state: STATE_UNKNOWN, reason: "", detail: "", latest: parseLatest(null),
               health: parseHealth(null), ageSeconds: NaN, showValues: false}
    var lr = input ? input.latest : null
    if (!lr) {
        return res
    }
    if (lr.kind === "network") {
        res.state = STATE_NO_SERVICE
        res.reason = "unreachable"
        return res
    }
    if (lr.kind === "http") {
        res.state = STATE_ERROR
        if (lr.status === 403)
            res.reason = "host_forbidden"
        else if (lr.status === 503)
            res.reason = "busy"
        else if (lr.status === 404)
            res.reason = "not_psud"
        else
            res.reason = "http"
        res.detail = "HTTP " + lr.status
        if (lr.data && typeof lr.data.error === "string")
            res.detail += ": " + lr.data.error.substring(0, 120)
        return res
    }
    var latest = parseLatest(lr.data)
    res.latest = latest
    if (lr.kind === "json" || !latest.valid) {
        res.state = STATE_ERROR
        res.reason = "bad_response"
        return res
    }

    var hr = input.health
    var health = (hr && hr.kind === "ok") ? parseHealth(hr.data) : parseHealth(null)
    res.health = health

    // Sample age: from the daemon first (latest.age_seconds, then /health),
    // for psud < 1.4.0 from the clock difference (with a tolerance).
    var age = latest.ageSeconds
    if (!isFinite(age) && health.valid)
        age = health.ageSeconds
    var clientClock = false
    if (!isFinite(age) && isFinite(latest.timestampUtc) && isFinite(input.nowUtc)) {
        age = Math.max(0, Math.floor(input.nowUtc - latest.timestampUtc))
        clientClock = true
    }
    res.ageSeconds = age

    var interval = clampInterval(input.intervalSeconds || 1)
    var staleAfter = health.valid && isFinite(health.staleAfter) && health.staleAfter > 0
        ? health.staleAfter : DEFAULT_STALE_AFTER_SECONDS
    // The sample may be older by the time between widget polls.
    staleAfter += interval
    if (clientClock)
        staleAfter += 5   // clock skew tolerance

    if (health.valid && health.status === "error") {
        res.state = STATE_ERROR
        res.reason = health.databaseOk ? "daemon_error" : "database"
        res.detail = health.reasons.join("; ")
        res.showValues = latest.hasSample
        return res
    }
    if (!latest.connected || (health.valid && health.status === "disconnected")) {
        res.state = STATE_DISCONNECTED
        res.reason = "disconnected"
        res.detail = health.lastError
        return res
    }
    if (!latest.hasSample) {
        res.state = STATE_STALE
        res.reason = "no_sample"
        return res
    }
    if (isFinite(age) && age > staleAfter) {
        res.state = STATE_STALE
        res.reason = "old_sample"
        res.showValues = true
        return res
    }
    res.showValues = true
    if ((latest.quality & QUALITY_HARD_MASK) !== 0) {
        res.state = STATE_WARNING
        res.reason = "bad_quality"
        return res
    }
    if (health.valid && health.status === "degraded") {
        res.state = STATE_WARNING
        res.reason = "degraded"
        res.detail = health.reasons.join("; ")
        return res
    }
    res.state = STATE_OK
    res.reason = (latest.quality & QUALITY_IMPLAUSIBLE) !== 0 ? "implausible" : ""
    return res
}

// ------------------------------------------------------------------ formatting

function formatNumber(value, decimals, decimalPoint) {
    if (!isFinite(value))
        return "--"
    var d = decimals
    if (d < 0)  // power: 1 decimal below 100 W, then whole watts (as in 1.0.4)
        d = Math.abs(value) < 100 ? 1 : 0
    var s = Number(value).toFixed(d)
    if (s === "-0" || /^-0\.0+$/.test(s))
        s = s.substring(1)
    if (decimalPoint && decimalPoint !== ".")
        s = s.replace(".", decimalPoint)
    return s
}

// Parameter value as "412 W"; "-- W" when missing.
function formatParameter(id, values, decimalPoint) {
    var info = parameterInfo(id)
    if (info === null)
        return "--"
    var v = values ? values[id] : NaN
    return formatNumber(v, info.decimals, decimalPoint) + " " + info.unit
}

// Sample age -> {key, n}; QML translates the key.
//   "now" (<1 s), "seconds", "minutes", "hours", "unknown"
function ageParts(seconds) {
    if (!isFinite(seconds) || seconds < 0)
        return {key: "unknown", n: 0}
    if (seconds < 1)
        return {key: "now", n: 0}
    if (seconds < 120)
        return {key: "seconds", n: Math.floor(seconds)}
    if (seconds < 7200)
        return {key: "minutes", n: Math.floor(seconds / 60)}
    return {key: "hours", n: Math.floor(seconds / 3600)}
}

// Detects resume from sleep: a wall clock gap between
// consecutive ticks much longer than the interval.
function isResumeGap(previousMs, nowMs, intervalSeconds) {
    if (!isFinite(previousMs) || previousMs <= 0 || !isFinite(nowMs))
        return false
    var interval = clampInterval(intervalSeconds) * 1000
    return (nowMs - previousMs) > Math.max(3 * interval, interval + 15000)
}
