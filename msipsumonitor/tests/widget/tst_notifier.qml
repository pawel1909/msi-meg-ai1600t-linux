import QtQuick
import QtTest

import "../../packaging/plasma/io.github.pawel.msipsumonitor.power/contents/ui/Notifier.js" as N
import "../../packaging/plasma/io.github.pawel.msipsumonitor.power/contents/ui/ApiClient.js" as Api

// Widget notification logic (Notifier.js) and event/session parsers
// (ApiClient.js). Time is passed explicitly, so the test does not wait.
// Run: sh msipsumonitor/tests/widget/run.sh
TestCase {
    name: "Notifier"

    readonly property double t0: 1797200000000   // ms
    readonly property int noon: 12 * 60

    function ev(id, type, level, startSec) {
        return {id: id, type: type, rule: type + "_rule", level: level,
                start_utc: startSec === undefined ? t0 / 1000 : startSec,
                active: true, description: "event " + id}
    }

    function baselined(cfg) {
        const st = N.createState()
        compare(N.observeEvents(st, cfg, [ev(1, "threshold", "critical")], t0, noon).length, 0)
        return st
    }

    function test_config_defaults_and_validation() {
        const c = N.makeConfig({})
        compare(c.enabled, true)
        compare(c.minLevel, "warning")
        compare(c.cooldownSeconds, 300)
        compare(c.quietEnabled, false)
        compare(c.quietStart, 22 * 60)
        compare(c.quietEnd, 7 * 60)
        compare(N.makeConfig({minLevel: "bogus"}).minLevel, "warning")
        compare(N.makeConfig({cooldownSeconds: 5}).cooldownSeconds, 30)
        compare(N.makeConfig({cooldownSeconds: 99999}).cooldownSeconds, 3600)
        compare(N.makeConfig({cooldownSeconds: "x"}).cooldownSeconds, 300)
        compare(N.parseClock("7:05", 0), 425)
        compare(N.parseClock("24:00", 11), 11)
        compare(N.parseClock("ab", 11), 11)
    }

    function test_quiet_hours_ranges() {
        const night = N.makeConfig({quietEnabled: true, quietStart: "22:00", quietEnd: "07:00"})
        verify(N.inQuietHours(night, 23 * 60))
        verify(N.inQuietHours(night, 3 * 60))
        verify(!N.inQuietHours(night, 7 * 60))
        verify(!N.inQuietHours(night, noon))
        const day = N.makeConfig({quietEnabled: true, quietStart: "09:00", quietEnd: "17:00"})
        verify(N.inQuietHours(day, noon))
        verify(!N.inQuietHours(day, 20 * 60))
        verify(!N.inQuietHours(N.makeConfig({quietEnabled: true, quietStart: "10:00", quietEnd: "10:00"}), 600))
        verify(!N.inQuietHours(N.makeConfig({quietEnabled: false}), 23 * 60))
    }

    function test_baseline_then_new_events_filtered_by_level() {
        const cfg = N.makeConfig({})
        const st = baselined(cfg)
        // An event already seen does not come back; a new info is below the "warning" level.
        const out = N.observeEvents(st, cfg, [ev(1, "threshold", "critical"), ev(2, "statistical", "info"),
                                              ev(3, "threshold", "warning")], t0 + 15000, noon)
        compare(out.length, 1)
        compare(out[0].kind, "event")
        compare(out[0].event.id, 3)
        compare(out[0].key, "event:threshold")
        const info = N.makeConfig({minLevel: "info"})
        compare(N.observeEvents(st, info, [ev(4, "statistical", "info")], t0 + 30000, noon).length, 1)
        const critical = N.makeConfig({minLevel: "critical"})
        compare(N.observeEvents(st, critical, [ev(5, "no_data", "warning")], t0 + 45000, noon).length, 0)
    }

    function test_communication_events_left_to_state_rule() {
        const cfg = N.makeConfig({})
        const st = baselined(cfg)
        compare(N.observeEvents(st, cfg, [ev(9, "communication", "critical")], t0 + 1000, noon).length, 0)
    }

    function test_disabled_switches() {
        const st = baselined(N.makeConfig({}))
        compare(N.observeEvents(st, N.makeConfig({enabled: false}), [ev(2, "threshold", "critical")], t0, noon).length, 0)
        compare(N.observeEvents(st, N.makeConfig({events: false}), [ev(3, "threshold", "critical")], t0, noon).length, 0)
        compare(N.observeState(st, N.makeConfig({communication: false}), "disconnected", t0, noon).length, 0)
    }

    // A storm of 100 events/min -> at most 1 notification per type per
    // cooldown period (the rest merged into one after the period ends).
    function test_event_storm_100_per_minute() {
        const cfg = N.makeConfig({cooldownSeconds: 300, minLevel: "info"})
        const st = baselined(cfg)
        const sent = []
        let id = 100
        // 10 minutes, polling every 15 s (like the widget), 25 new events per
        // poll = 100/min, two alternating types.
        for (let tick = 1; tick <= 40; ++tick) {
            const now = t0 + tick * 15000
            const batch = []
            for (let k = 0; k < 25; ++k) {
                id += 1
                batch.push(ev(id, k % 2 === 0 ? "threshold" : "statistical", k % 5 === 0 ? "critical" : "warning",
                              now / 1000 - 1))
            }
            const out = N.observeEvents(st, cfg, batch, now, noon).concat(N.flush(st, cfg, now, noon))
            for (let i = 0; i < out.length; ++i)
                sent.push({key: out[i].key, kind: out[i].kind, count: out[i].count, timeMs: now,
                           level: out[i].level})
        }
        // For every type: distance between notifications >= the cooldown period.
        const byKey = {}
        for (let i = 0; i < sent.length; ++i) {
            const s = sent[i]
            if (byKey[s.key] !== undefined)
                verify(s.timeMs - byKey[s.key] >= cfg.cooldownSeconds * 1000,
                       "notification too soon " + s.key + " after " + (s.timeMs - byKey[s.key]) + " ms")
            byKey[s.key] = s.timeMs
        }
        compare(Object.keys(byKey).sort(), ["event:statistical", "event:threshold"])
        // 10 min / 5 min: the first + 1 merged per type (at t=5 min); t=10 min
        // is exactly 600 s from the start - merged no. 2.
        verify(sent.length <= 2 * 3, "sent " + sent.length)
        verify(sent.length >= 4)
        const merged = sent.filter((s) => s.kind === "events_merged")
        verify(merged.length >= 2)
        verify(merged[0].count > 100, "merged counts the skipped: " + merged[0].count)
        compare(merged[0].level, "critical")
        // How many events got "single" notifications vs all: 1000.
        compare(id - 100, 1000)
    }

    function test_merged_flush_waits_for_cooldown() {
        const cfg = N.makeConfig({cooldownSeconds: 60})
        const st = baselined(cfg)
        compare(N.observeEvents(st, cfg, [ev(2, "threshold", "warning")], t0, noon).length, 1)
        compare(N.observeEvents(st, cfg, [ev(3, "threshold", "warning"), ev(4, "threshold", "critical")],
                                t0 + 10000, noon).length, 0)
        compare(N.flush(st, cfg, t0 + 59000, noon).length, 0)
        const out = N.flush(st, cfg, t0 + 60000, noon)
        compare(out.length, 1)
        compare(out[0].kind, "events_merged")
        compare(out[0].count, 2)
        compare(out[0].level, "critical")
        compare(out[0].types, ["threshold"])
        compare(N.flush(st, cfg, t0 + 200000, noon).length, 0)
    }

    function test_quiet_hours_suppress_but_allow_critical() {
        const cfg = N.makeConfig({quietEnabled: true, quietStart: "22:00", quietEnd: "07:00"})
        const st = baselined(cfg)
        compare(N.observeEvents(st, cfg, [ev(2, "threshold", "warning")], t0, 23 * 60).length, 0)
        compare(N.observeEvents(st, cfg, [ev(3, "no_data", "critical")], t0, 23 * 60).length, 1)
        const strict = N.makeConfig({quietEnabled: true, quietAllowCritical: false})
        compare(N.observeEvents(st, strict, [ev(4, "statistical", "critical")], t0, 23 * 60).length, 0)
        // After quiet hours it works normally (another type, no cooldown).
        compare(N.observeEvents(st, cfg, [ev(5, "invalid_reading", "warning")], t0, 8 * 60).length, 1)
    }

    function test_communication_lost_and_restored() {
        const cfg = N.makeConfig({})
        const st = N.createState()
        compare(N.observeState(st, cfg, "ok", t0, noon).length, 0)
        let out = N.observeState(st, cfg, "disconnected", t0 + 1000, noon)
        compare(out.length, 1)
        compare(out[0].kind, "comm_lost")
        compare(N.observeState(st, cfg, "disconnected", t0 + 2000, noon).length, 0)
        out = N.observeState(st, cfg, "ok", t0 + 3000, noon)
        compare(out.length, 1)
        compare(out[0].kind, "comm_restored")
        // Flicker within the cooldown period: the loss is not reported, so
        // neither is the return.
        compare(N.observeState(st, cfg, "disconnected", t0 + 4000, noon).length, 0)
        compare(N.observeState(st, cfg, "ok", t0 + 5000, noon).length, 0)
        // Merged after the period: 1 (the skipped loss).
        out = N.flush(st, cfg, t0 + 1000 + 300000, noon)
        compare(out.length, 1)
        compare(out[0].kind, "comm_lost")
        compare(out[0].count, 1)
    }

    function test_service_down_after_30_seconds_and_restore() {
        const cfg = N.makeConfig({})
        const st = N.createState()
        N.observeState(st, cfg, "ok", t0, noon)
        compare(N.observeState(st, cfg, "no_service", t0 + 1000, noon).length, 0)
        compare(N.observeState(st, cfg, "no_service", t0 + 30000, noon).length, 0)
        const out = N.observeState(st, cfg, "no_service", t0 + 31000, noon)
        compare(out.length, 1)
        compare(out[0].kind, "service_down")
        compare(out[0].level, "critical")
        compare(N.observeState(st, cfg, "no_service", t0 + 60000, noon).length, 0)
        const back = N.observeState(st, cfg, "ok", t0 + 90000, noon)
        compare(back.length, 1)
        compare(back[0].kind, "service_restored")
        // Short outage (< 30 s): no notifications.
        compare(N.observeState(st, cfg, "no_service", t0 + 100000, noon).length, 0)
        compare(N.observeState(st, cfg, "ok", t0 + 120000, noon).length, 0)
        // After the service returns the first event list is the baseline again.
        compare(st.baseline, false)
    }

    function test_unknown_state_ignored_and_urgency() {
        const st = N.createState()
        compare(N.observeState(st, N.makeConfig({}), "unknown", t0, noon).length, 0)
        compare(N.urgencyName("critical"), "high")
        compare(N.urgencyName("warning"), "normal")
        compare(N.urgencyName("info"), "low")
    }

    function test_seen_pruning() {
        const cfg = N.makeConfig({})
        const st = baselined(cfg)
        verify(st.seen[1] !== undefined)
        N.observeEvents(st, cfg, [], t0 + (N.SEEN_KEEP_SECONDS + 10) * 1000, noon)
        compare(st.seen[1], undefined)
        compare(N.observeEvents(st, cfg, "x", t0, noon).length, 0)
    }

    // ---------------------------------------------- ApiClient.js: F8
    function test_parse_events_and_sessions() {
        const e = Api.parseEvents({events: [{id: 1, type: "threshold", level: "warning", active: true, start_utc: 5},
                                            {id: 2, type: "no_data", level: "critical", active: true, start_utc: 1},
                                            {id: 3, type: "service", level: "info", active: false},
                                            {type: "bad"}, null]})
        verify(e.valid)
        compare(e.events.length, 3)
        compare(e.active.length, 2)
        compare(e.active[0].id, 2)
        verify(!Api.parseEvents({}).valid)

        const s = Api.parseSessionCurrent({session: {id: 4, profile: "gaming", name: "X", start_utc: 100,
                                                     stop_utc: null, active: true}, writable: true})
        verify(s.valid && s.active && s.writable)
        compare(s.id, 4)
        compare(s.profile, "gaming")
        const none = Api.parseSessionCurrent({session: null, writable: false})
        verify(none.valid && !none.active && !none.writable)
        verify(!Api.parseSessionCurrent(null).valid)
        compare(Api.sessionStartBody("gaming"), '{"profile":"gaming"}')
        compare(Api.sessionStartBody("evil\""), '{"profile":"custom"}')
        compare(Api.sessionStopBody(4), '{"id":4}')
        compare(Api.sessionStopBody(0), "{}")
        compare(Api.durationParts(3725).key, "hours")
        compare(Api.durationParts(3725).m, 2)
        compare(Api.durationParts(65).s, 5)
        compare(Api.durationParts(NaN).key, "unknown")
    }
}
