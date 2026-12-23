.pragma library

// Widget notification logic, independent of Plasma (tests:
// msipsumonitor/tests/widget/tst_notifier.qml). This file decides WHETHER
// and ABOUT WHAT to notify; QML does the text and sending (org.kde.notification).
//
// Sources:
//   - new psud events from /api/v1/events (level filter, without the
//     "communication" type - a lost PSU connection has its own rule),
//   - PSU connection lost and restored (widget state "disconnected"),
//   - service failure: psud not answering for more than SERVICE_DOWN_SECONDS.
//
// Flood protection: for every key (kind + event type) at most
// one notification per cooldown period; events in that
// time are counted and go out as one merged notification once the
// period ends. Quiet hours skip notifications (critical ones may
// get through, an option).
//
// The state is a plain JS object; functions return a list of notifications:
//   {key, kind, level, count, event, types}
//   kind: "event" | "events_merged" | "comm_lost" | "comm_restored"
//         | "service_down" | "service_restored"

var SERVICE_DOWN_SECONDS = 30
var DEFAULT_COOLDOWN_SECONDS = 300
var MIN_COOLDOWN_SECONDS = 30
var MAX_COOLDOWN_SECONDS = 3600
var SEEN_KEEP_SECONDS = 3600
var EVENTS_WINDOW_SECONDS = 600
var LEVELS = ["info", "warning", "critical"]

function levelRank(level) {
    return LEVELS.indexOf(level)
}

function clampCooldown(seconds) {
    const n = Math.round(Number(seconds))
    if (!isFinite(n))
        return DEFAULT_COOLDOWN_SECONDS
    return Math.max(MIN_COOLDOWN_SECONDS, Math.min(MAX_COOLDOWN_SECONDS, n))
}

// "HH:MM" -> minutes since midnight; invalid text -> fallback.
function parseClock(text, fallback) {
    const m = /^\s*(\d{1,2}):(\d{2})\s*$/.exec(String(text))
    if (m === null)
        return fallback
    const h = parseInt(m[1], 10)
    const min = parseInt(m[2], 10)
    if (h > 23 || min > 59)
        return fallback
    return h * 60 + min
}

// Configuration from Plasmoid.configuration (validated values).
function makeConfig(c) {
    c = c || {}
    const level = LEVELS.indexOf(c.minLevel) >= 0 ? c.minLevel : "warning"
    return {
        enabled: c.enabled !== false,
        events: c.events !== false,
        minLevel: level,
        communication: c.communication !== false,
        service: c.service !== false,
        cooldownSeconds: clampCooldown(c.cooldownSeconds === undefined ? DEFAULT_COOLDOWN_SECONDS : c.cooldownSeconds),
        quietEnabled: c.quietEnabled === true,
        quietStart: parseClock(c.quietStart, 22 * 60),
        quietEnd: parseClock(c.quietEnd, 7 * 60),
        quietAllowCritical: c.quietAllowCritical !== false
    }
}

// Whether the minute of day (0..1439) is within quiet hours; the range may
// cross midnight (22:00-07:00). start == end = no quiet hours.
function inQuietHours(cfg, minuteOfDay) {
    if (!cfg.quietEnabled || cfg.quietStart === cfg.quietEnd)
        return false
    if (cfg.quietStart < cfg.quietEnd)
        return minuteOfDay >= cfg.quietStart && minuteOfDay < cfg.quietEnd
    return minuteOfDay >= cfg.quietStart || minuteOfDay < cfg.quietEnd
}

function createState() {
    return {
        baseline: false,          // the first event list is only remembered
        seen: {},                 // event id -> last seen (UTC s)
        commLost: false,          // stan "disconnected" widziany
        commNotified: false,      // "connection lost" was sent
        serviceDownSinceMs: 0,    // 0 = the service answers
        serviceNotified: false,
        lastSentMs: {},           // key -> time of the last notification
        pending: {}               // key -> {count, level, kind, types}
    }
}

// Common gate: quiet hours + cooldown + merging.
// item: {key, kind, level, event?}; minuteOfDay: local time.
function gate(state, cfg, item, nowMs, minuteOfDay, out) {
    if (inQuietHours(cfg, minuteOfDay) && !(cfg.quietAllowCritical && item.level === "critical"))
        return false
    const last = state.lastSentMs[item.key]
    if (last !== undefined && nowMs - last < cfg.cooldownSeconds * 1000) {
        const p = state.pending[item.key] || {count: 0, level: item.level, kind: item.kind, types: []}
        p.count += 1
        if (levelRank(item.level) > levelRank(p.level))
            p.level = item.level
        if (item.event && p.types.indexOf(item.event.type) < 0)
            p.types.push(item.event.type)
        state.pending[item.key] = p
        return false
    }
    state.lastSentMs[item.key] = nowMs
    const p = state.pending[item.key]
    if (p !== undefined) {
        // The period has passed and skipped ones are waiting: one merged with the current.
        delete state.pending[item.key]
        if (levelRank(item.level) > levelRank(p.level))
            p.level = item.level
        if (item.event && p.types.indexOf(item.event.type) < 0)
            p.types.push(item.event.type)
        out.push({key: item.key, kind: p.kind === "event" ? "events_merged" : p.kind,
                  level: p.level, count: p.count + 1, event: null, types: p.types})
        return true
    }
    out.push({key: item.key, kind: item.kind, level: item.level, count: 1,
              event: item.event || null, types: item.event ? [item.event.type] : []})
    return true
}

// Merged notifications after the cooldown period. Called on every
// poll (also without new data).
function flush(state, cfg, nowMs, minuteOfDay) {
    const out = []
    const keys = Object.keys(state.pending)
    for (let i = 0; i < keys.length; ++i) {
        const key = keys[i]
        const p = state.pending[key]
        const last = state.lastSentMs[key] || 0
        if (nowMs - last < cfg.cooldownSeconds * 1000)
            continue
        delete state.pending[key]
        if (inQuietHours(cfg, minuteOfDay) && !(cfg.quietAllowCritical && p.level === "critical"))
            continue
        state.lastSentMs[key] = nowMs
        out.push({key: key, kind: p.kind === "event" ? "events_merged" : p.kind,
                  level: p.level, count: p.count, event: null, types: p.types})
    }
    return out
}

// Events from /events (list of API objects). The first call after
// start (or after the service returns) only remembers the events it sees.
function observeEvents(state, cfg, events, nowMs, minuteOfDay) {
    const out = []
    if (!Array.isArray(events))
        return out
    const nowUtc = nowMs / 1000
    const fresh = []
    for (let i = 0; i < events.length; ++i) {
        const e = events[i]
        if (e === null || typeof e !== "object" || typeof e.id !== "number")
            continue
        if (state.seen[e.id] === undefined)
            fresh.push(e)
        state.seen[e.id] = nowUtc           // last seen in a response
    }
    // Cleanup: an event missing from the responses for an hour will
    // not come back (the polling window is EVENTS_WINDOW_SECONDS).
    const ids = Object.keys(state.seen)
    for (let i = 0; i < ids.length; ++i) {
        if (state.seen[ids[i]] < nowUtc - SEEN_KEEP_SECONDS)
            delete state.seen[ids[i]]
    }
    if (!state.baseline) {
        state.baseline = true
        return out
    }
    if (!cfg.enabled || !cfg.events)
        return out
    fresh.sort(function(a, b) { return (a.start_utc || 0) - (b.start_utc || 0) || a.id - b.id })
    for (let i = 0; i < fresh.length; ++i) {
        const e = fresh[i]
        if (e.type === "communication")
            continue
        if (levelRank(e.level) < levelRank(cfg.minLevel))
            continue
        gate(state, cfg, {key: "event:" + e.type, kind: "event", level: e.level, event: e},
             nowMs, minuteOfDay, out)
    }
    return out
}

// Widget state after every polling cycle (ApiClient.js: ok, warning,
// stale, disconnected, error, no_service, unknown).
function observeState(state, cfg, psuState, nowMs, minuteOfDay) {
    const out = []
    if (psuState === "unknown")
        return out

    // ---- psud service
    if (psuState === "no_service") {
        if (state.serviceDownSinceMs === 0)
            state.serviceDownSinceMs = nowMs
        if (!state.serviceNotified && nowMs - state.serviceDownSinceMs >= SERVICE_DOWN_SECONDS * 1000 &&
            cfg.enabled && cfg.service) {
            state.serviceNotified = gate(state, cfg, {key: "service", kind: "service_down", level: "critical"},
                                         nowMs, minuteOfDay, out)
        }
        return out
    }
    if (state.serviceDownSinceMs !== 0) {
        state.serviceDownSinceMs = 0
        // After a service outage new events are counted afresh (no flood of
        // old events from the polling window).
        state.baseline = false
        if (state.serviceNotified && cfg.enabled && cfg.service)
            out.push({key: "service", kind: "service_restored", level: "info", count: 1, event: null, types: []})
        state.serviceNotified = false
    }

    // ---- PSU connection
    if (psuState === "disconnected") {
        if (!state.commLost) {
            state.commLost = true
            if (cfg.enabled && cfg.communication)
                state.commNotified = gate(state, cfg, {key: "communication", kind: "comm_lost", level: "warning"},
                                          nowMs, minuteOfDay, out)
        }
    } else if (psuState === "ok" || psuState === "warning" || psuState === "stale") {
        if (state.commLost) {
            state.commLost = false
            if (state.commNotified && cfg.enabled && cfg.communication)
                out.push({key: "communication", kind: "comm_restored", level: "info", count: 1, event: null, types: []})
            state.commNotified = false
        }
    }
    return out
}

// Level -> KNotification urgency (Notification.*Urgency). Critical ones do
// not use CriticalUrgency, to respect "Do not disturb".
function urgencyName(level) {
    switch (level) {
    case "critical": return "high"
    case "warning": return "normal"
    default: return "low"
    }
}
