import QtQuick
import org.kde.kirigami as Kirigami
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.plasmoid

import "ApiClient.js" as Api
import "Notifier.js" as Notifier

// MSI PSU widget 2.1.0. The widget reads the local psud HTTP API (GET) and never
// talks to USB. The only write is the optional start/stop of a measurement
// session (POST /api/v1/sessions/*, disabled by default).
// Parsing and state logic is in ApiClient.js, notification logic
// in Notifier.js (tests: msipsumonitor/tests/widget/); here: polling,
// i18n texts, tooltip, notifications and representations.
PlasmoidItem {
    id: root

    readonly property string applicationUrl: "msipsumonitor://launch"

    // ------------------------------------------------------------ konfiguracja
    readonly property var normalizedUrl: Api.normalizeBaseUrl(Plasmoid.configuration.apiUrl)
    readonly property string baseUrl: normalizedUrl.url
    readonly property int intervalSeconds: Api.clampInterval(Plasmoid.configuration.refreshInterval)
    readonly property string compactParameter:
        Api.isParameter(Plasmoid.configuration.compactParameter)
            ? Plasmoid.configuration.compactParameter : Api.DEFAULT_COMPACT_PARAMETER
    readonly property var fullParameters: Api.sanitizeFields(Plasmoid.configuration.fullParameters)
    readonly property bool clickOpensApplication: Plasmoid.configuration.clickAction !== "popup"
    readonly property bool compactStateText: Plasmoid.configuration.compactStateText === true
    // Notifications and sessions.
    readonly property var notifyConfig: Notifier.makeConfig({
        enabled: Plasmoid.configuration.notifyEnabled,
        events: Plasmoid.configuration.notifyEvents,
        minLevel: Plasmoid.configuration.notifyMinLevel,
        communication: Plasmoid.configuration.notifyCommunication,
        service: Plasmoid.configuration.notifyService,
        cooldownSeconds: Plasmoid.configuration.notifyCooldownSeconds,
        quietEnabled: Plasmoid.configuration.quietHoursEnabled,
        quietStart: Plasmoid.configuration.quietHoursStart,
        quietEnd: Plasmoid.configuration.quietHoursEnd,
        quietAllowCritical: Plasmoid.configuration.quietHoursAllowCritical
    })
    readonly property bool sessionControls: Plasmoid.configuration.sessionControls === true
    readonly property string sessionProfile: Api.SESSION_PROFILES.indexOf(Plasmoid.configuration.sessionProfile) >= 0
        ? Plasmoid.configuration.sessionProfile : "custom"

    // ------------------------------------------------------------------- state
    // Result of Api.classify(); replaced as a whole so that bindings refresh.
    property var status: ({state: Api.STATE_UNKNOWN, reason: "", detail: "",
                           ageSeconds: NaN, showValues: false,
                           latest: Api.parseLatest(null), health: Api.parseHealth(null)})
    readonly property string psuState: status.state
    property var energyToday: ({kwh: NaN, input: false})
    property var energyTotal: ({kwh: NaN, input: false})
    property var version: ({valid: false, revision: NaN, daemon: ""})
    property bool healthSupported: true
    property double healthRecheckMs: 0
    property double energyRefreshMs: 0
    property double lastTickMs: 0
    readonly property string decimalPoint: Qt.locale().decimalPoint

    // The current polling cycle (latest + health).
    property int cycleSerial: 0
    property var cycleLatest: null
    property var cycleHealth: null
    property bool cycleExpectsHealth: false
    // Active requests: name -> {xhr, serial, startedMs}
    property var activeRequests: ({})
    property int requestSerial: 0

    readonly property int requestTimeoutMs: 3000

    // Events (psud >= 1.7.0) and sessions (psud >= 1.8.0).
    readonly property bool eventsSupported: version.valid && version.revision >= Api.REVISION_EVENTS
    readonly property bool sessionsSupported: version.valid && version.revision >= Api.REVISION_SESSIONS
    property var activeEvents: []
    property double eventsRefreshMs: 0
    property var session: Api.parseSessionCurrent(null)
    property double sessionRefreshMs: 0
    property bool sessionBusy: false
    property string sessionError: ""
    property var notifierState: Notifier.createState()
    // Last sent notifications (for tests and preview), at most 50.
    property var sentNotifications: []
    readonly property bool notificationsAvailable: notificationLoader.status === Loader.Ready

    // ---------------------------------------------------------- general look
    Plasmoid.icon: "io.github.pawel.msipsumonitor"
    Plasmoid.title: i18n("MSI PSU Power")
    Plasmoid.status: (psuState === Api.STATE_OK || psuState === Api.STATE_UNKNOWN)
        ? PlasmaCore.Types.ActiveStatus : PlasmaCore.Types.NeedsAttentionStatus

    switchWidth: Kirigami.Units.gridUnit * 12
    switchHeight: Kirigami.Units.gridUnit * 8

    toolTipMainText: i18n("MSI PSU: %1", stateText(psuState))
    toolTipSubText: tooltipLines().join("\n")
    toolTipTextFormat: Text.PlainText

    compactRepresentation: CompactRepresentation {
        widget: root
    }

    fullRepresentation: FullRepresentation {
        widget: root
    }

    Plasmoid.contextualActions: [
        PlasmaCore.Action {
            text: i18n("Open MSI PSU Monitor")
            icon.name: "io.github.pawel.msipsumonitor"
            onTriggered: root.launchApplication()
        },
        PlasmaCore.Action {
            text: i18n("Refresh now")
            icon.name: "view-refresh"
            onTriggered: root.refreshNow()
        }
    ]

    // ---------------------------------------------------------------- teksty
    function stateText(s) {
        switch (s) {
        case Api.STATE_OK: return i18n("Normal")
        case Api.STATE_WARNING: return i18n("Warning")
        case Api.STATE_STALE: return i18n("Stale data")
        case Api.STATE_DISCONNECTED: return i18n("PSU disconnected")
        case Api.STATE_ERROR: return i18n("psud error")
        case Api.STATE_NO_SERVICE: return i18n("psud not running")
        default: return i18n("Connecting…")
        }
    }

    function ageText(seconds) {
        const a = Api.ageParts(seconds)
        switch (a.key) {
        case "now": return i18n("just now")
        case "seconds": return i18np("%1 s ago", "%1 s ago", a.n)
        case "minutes": return i18np("%1 min ago", "%1 min ago", a.n)
        case "hours": return i18np("%1 h ago", "%1 h ago", a.n)
        default: return i18n("unknown")
        }
    }

    function reasonText(st) {
        switch (st.reason) {
        case "unreachable": return i18n("No response from %1. Is psud.service running?", baseUrl)
        case "host_forbidden": return i18n("psud rejected the request (Host header). Use 127.0.0.1 or localhost in the API address.")
        case "busy": return i18n("psud is overloaded (HTTP 503).")
        case "not_psud": return i18n("Endpoint not found. Is this the psud API address?")
        case "http": return i18n("Unexpected response: %1", st.detail)
        case "bad_response": return i18n("Invalid response from psud.")
        case "database": return i18n("psud cannot read or write its database.")
        case "daemon_error": return i18n("psud reports an error: %1", st.detail)
        case "disconnected":
            return st.detail.length > 0
                ? i18n("psud is running, but the PSU does not respond over USB (%1).", st.detail)
                : i18n("psud is running, but the PSU does not respond over USB.")
        case "no_sample": return i18n("Waiting for the first sample.")
        case "old_sample": return i18n("The last sample is from %1.", ageText(st.ageSeconds))
        case "bad_quality": return i18n("The last sample failed validation; values may be wrong.")
        case "degraded": return i18n("psud reports degraded operation: %1", st.detail)
        case "implausible": return i18n("Some values are unusual.")
        default: return ""
        }
    }

    function parameterLabel(id) {
        switch (id) {
        case "power": return i18n("Power")
        case "efficiency": return i18n("Efficiency")
        case "inputPower": return i18n("Input power (est.)")
        case "temperature": return i18n("Temperature")
        case "fan": return i18n("Fan")
        case "v12": return i18n("12 V voltage")
        case "i12": return i18n("12 V current")
        case "v5": return i18n("5 V voltage")
        case "i5": return i18n("5 V current")
        case "v3v3": return i18n("3.3 V voltage")
        case "i3v3": return i18n("3.3 V current")
        case "energyToday": return i18n("Energy today")
        case "energyTotal": return i18n("Energy total")
        default: return id
        }
    }

    function currentValues() {
        const v = {}
        const src = status.showValues ? status.latest.values : {}
        for (let i = 0; i < Api.PARAMETERS.length; ++i)
            v[Api.PARAMETERS[i].id] = src[Api.PARAMETERS[i].id]
        // Energy comes from the database, so it is valid even without a PSU
        // connection as long as psud answers.
        const energyVisible = psuState !== Api.STATE_NO_SERVICE && psuState !== Api.STATE_UNKNOWN
        v.energyToday = energyVisible ? energyToday.kwh : NaN
        v.energyTotal = energyVisible ? energyTotal.kwh : NaN
        return v
    }

    function parameterValue(id) {
        return Api.formatParameter(id, currentValues(), decimalPoint)
    }

    function tooltipLines() {
        const lines = []
        const reason = reasonText(status)
        if (reason.length > 0)
            lines.push(reason)
        const v = currentValues()
        const f = (id) => Api.formatParameter(id, v, decimalPoint)
        if (status.showValues)
            lines.push(i18n("Power %1 · %2 · %3", f("power"), f("temperature"), f("fan")))
        if (isFinite(v.energyToday))
            lines.push(i18n("Energy today: %1", f("energyToday")))
        if (isFinite(status.ageSeconds))
            lines.push(i18n("Sample: %1", ageText(status.ageSeconds)))
        if (status.latest.source === "simulated")
            lines.push(i18n("Source: simulator (not real PSU data)"))
        return lines
    }

    function levelText(level) {
        switch (level) {
        case "critical": return i18n("Critical")
        case "warning": return i18n("Warning")
        default: return i18n("Information")
        }
    }

    function eventTypeText(type) {
        switch (type) {
        case "threshold": return i18n("Threshold")
        case "statistical": return i18n("Unusual change")
        case "communication": return i18n("Communication")
        case "invalid_reading": return i18n("Invalid reading")
        case "no_data": return i18n("No data")
        case "service": return i18n("Service")
        default: return type
        }
    }

    function profileText(profile) {
        switch (profile) {
        case "idle": return i18n("Idle")
        case "gaming": return i18n("Gaming")
        case "high_load": return i18n("High load")
        case "benchmark": return i18n("Benchmark")
        case "custom": return i18n("Custom")
        default: return profile
        }
    }

    function durationText(seconds) {
        const d = Api.durationParts(seconds)
        switch (d.key) {
        case "hours": return i18n("%1 h %2 min", d.h, d.m)
        case "minutes": return i18n("%1 min %2 s", d.m, d.s)
        case "seconds": return i18n("%1 s", d.s)
        default: return "--"
        }
    }

    // Powiadomienie z Notifier.js -> {title, text, icon, urgency}
    function notificationContent(n) {
        switch (n.kind) {
        case "event": {
            const e = n.event
            return {title: i18n("MSI PSU: %1 – %2", levelText(n.level), eventTypeText(e.type)),
                    text: typeof e.description === "string" && e.description.length > 0
                        ? e.description.substring(0, 300) : e.rule,
                    icon: n.level === "critical" ? "dialog-error"
                        : n.level === "warning" ? "dialog-warning" : "dialog-information"}
        }
        case "events_merged":
            return {title: i18np("MSI PSU: %1 more event", "MSI PSU: %1 more events", n.count),
                    text: i18n("%1. Grouped to avoid flooding; details in MSI PSU Monitor → Events.",
                               n.types.map(eventTypeText).join(", ")),
                    icon: n.level === "critical" ? "dialog-error" : "dialog-warning"}
        case "comm_lost":
            return {title: i18n("MSI PSU: PSU disconnected"), text: reasonText(status),
                    icon: "network-disconnect"}
        case "comm_restored":
            return {title: i18n("MSI PSU: connection restored"),
                    text: i18n("psud reads the PSU again."), icon: "io.github.pawel.msipsumonitor"}
        case "service_down":
            return {title: i18n("MSI PSU: psud not responding"),
                    text: i18n("No response from %1 for over %2 s. Is psud.service running?",
                               baseUrl, Notifier.SERVICE_DOWN_SECONDS),
                    icon: "process-stop"}
        case "service_restored":
            return {title: i18n("MSI PSU: psud is running again"),
                    text: i18n("The psud API responds again."), icon: "io.github.pawel.msipsumonitor"}
        default:
            return {title: i18n("MSI PSU"), text: "", icon: "io.github.pawel.msipsumonitor"}
        }
    }

    function deliver(list) {
        if (list.length === 0)
            return
        const log = sentNotifications.slice(Math.max(0, sentNotifications.length + list.length - 50))
        for (let i = 0; i < list.length; ++i) {
            const c = notificationContent(list[i])
            const urgency = Notifier.urgencyName(list[i].level)
            if (notificationLoader.item !== null)
                notificationLoader.item.send(c.title, c.text, c.icon, urgency)
            log.push({kind: list[i].kind, key: list[i].key, level: list[i].level, count: list[i].count,
                      title: c.title, text: c.text, urgency: urgency, timeMs: Date.now()})
        }
        sentNotifications = log
    }

    function minuteOfDay() {
        const d = new Date()
        return d.getHours() * 60 + d.getMinutes()
    }

    function notifyState() {
        const nowMs = Date.now()
        deliver(Notifier.observeState(notifierState, notifyConfig, psuState, nowMs, minuteOfDay()))
        deliver(Notifier.flush(notifierState, notifyConfig, nowMs, minuteOfDay()))
    }

    // ---------------------------------------------------------------- akcje
    function launchApplication() {
        Qt.openUrlExternally(applicationUrl)
    }

    function refreshNow() {
        energyRefreshMs = 0
        healthRecheckMs = 0
        eventsRefreshMs = 0
        sessionRefreshMs = 0
        abortRequest("latest")
        abortRequest("health")
        poll()
    }

    // Session start/stop (POST, the widget's only write). psud requires
    // X-PSU-Client and Content-Type application/json (CSRF protection).
    function startSession() {
        sessionBusy = true
        sessionError = ""
        post("sessionWrite", "sessions/start", Api.sessionStartBody(sessionProfile), sessionWritten)
    }

    function stopSession() {
        sessionBusy = true
        sessionError = ""
        post("sessionWrite", "sessions/stop", Api.sessionStopBody(session.id), sessionWritten)
    }

    function sessionWritten(resp) {
        sessionBusy = false
        const r = Api.interpretResponse(resp)
        if (r.kind !== "ok") {
            // XMLHttpRequest in Qt 6 returns status 0 (as for no response) for
            // HTTP 409, i.e. when the session was started/stopped elsewhere.
            const detail = r.data && typeof r.data.error === "string" ? r.data.error.substring(0, 200)
                         : r.kind === "network" ? i18n("no response, or the session was already started or stopped elsewhere")
                         : ("HTTP " + r.status)
            sessionError = i18n("Session change failed: %1", detail)
        }
        sessionRefreshMs = 0
        requestSession()
    }

    function requestSession() {
        sessionRefreshMs = Date.now() + 10000
        request("session", "sessions/current", function(resp) {
            const r = Api.interpretResponse(resp)
            root.session = r.kind === "ok" ? Api.parseSessionCurrent(r.data) : Api.parseSessionCurrent(null)
        })
    }

    function requestEvents() {
        eventsRefreshMs = Date.now() + 15000
        const nowUtc = Math.floor(Date.now() / 1000)
        request("events", "events?from=" + (nowUtc - Notifier.EVENTS_WINDOW_SECONDS) + "&to=" + (nowUtc + 60) +
                "&limit=500", function(resp) {
            const r = Api.interpretResponse(resp)
            if (r.kind !== "ok")
                return
            const parsed = Api.parseEvents(r.data)
            if (!parsed.valid)
                return
            root.activeEvents = parsed.active
            root.deliver(Notifier.observeEvents(root.notifierState, root.notifyConfig, parsed.events,
                                                Date.now(), root.minuteOfDay()))
        })
    }

    // ------------------------------------------------------------ HTTP (GET)
    function abortRequest(name) {
        const entry = activeRequests[name]
        if (entry === undefined)
            return
        delete activeRequests[name]
        entry.xhr.abort()
    }

    function abortAll() {
        const names = Object.keys(activeRequests)
        for (let i = 0; i < names.length; ++i)
            abortRequest(names[i])
    }

    function request(name, path, callback) {
        abortRequest(name)
        requestSerial += 1
        const serial = requestSerial
        const xhr = new XMLHttpRequest()
        activeRequests[name] = {xhr: xhr, serial: serial, startedMs: Date.now()}
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE)
                return
            const entry = root.activeRequests[name]
            if (entry === undefined || entry.serial !== serial)
                return
            delete root.activeRequests[name]
            callback({status: xhr.status, text: xhr.responseText, failed: xhr.status === 0})
        }
        xhr.open("GET", Api.endpoint(baseUrl, path))
        xhr.send()
    }

    function post(name, path, body, callback) {
        abortRequest(name)
        requestSerial += 1
        const serial = requestSerial
        const xhr = new XMLHttpRequest()
        activeRequests[name] = {xhr: xhr, serial: serial, startedMs: Date.now()}
        xhr.onreadystatechange = function() {
            if (xhr.readyState !== XMLHttpRequest.DONE)
                return
            const entry = root.activeRequests[name]
            if (entry === undefined || entry.serial !== serial)
                return
            delete root.activeRequests[name]
            callback({status: xhr.status, text: xhr.responseText, failed: xhr.status === 0})
        }
        xhr.open("POST", Api.endpoint(baseUrl, path))
        xhr.setRequestHeader("X-PSU-Client", Api.CLIENT_ID)
        xhr.setRequestHeader("Content-Type", "application/json")
        xhr.send(body)
    }

    function poll() {
        const nowMs = Date.now()
        if (Api.isResumeGap(lastTickMs, nowMs, intervalSeconds)) {
            // Resume from sleep: refresh everything at once.
            energyRefreshMs = 0
            healthRecheckMs = 0
            abortAll()
        }
        lastTickMs = nowMs

        // The previous cycle is still running: add no requests unless the
        // time limit has passed - then the service is not answering.
        const running = activeRequests.latest !== undefined || activeRequests.health !== undefined
        if (running && cycleSerial > 0) {
            const started = Math.min(activeRequests.latest ? activeRequests.latest.startedMs : nowMs,
                                     activeRequests.health ? activeRequests.health.startedMs : nowMs)
            if (nowMs - started < requestTimeoutMs)
                return
            abortRequest("latest")
            abortRequest("health")
            finishCycle({kind: "network", status: 0, data: null}, null)
        }

        if (!healthSupported && nowMs >= healthRecheckMs)
            healthSupported = true

        cycleSerial += 1
        const serial = cycleSerial
        cycleLatest = null
        cycleHealth = null
        cycleExpectsHealth = healthSupported

        request("latest", "telemetry/latest", function(resp) {
            if (serial !== root.cycleSerial)
                return
            root.cycleLatest = Api.interpretResponse(resp)
            root.tryFinishCycle(serial)
        })
        if (cycleExpectsHealth) {
            request("health", "health", function(resp) {
                if (serial !== root.cycleSerial)
                    return
                const h = Api.interpretResponse(resp)
                if (h.kind === "http" && h.status === 404) {
                    // psud < 1.4.0: work with telemetry/latest alone.
                    root.healthSupported = false
                    root.healthRecheckMs = Date.now() + 60000
                }
                root.cycleHealth = h
                root.tryFinishCycle(serial)
            })
        }
    }

    function tryFinishCycle(serial) {
        if (serial !== cycleSerial || cycleLatest === null)
            return
        if (cycleExpectsHealth && cycleHealth === null)
            return
        finishCycle(cycleLatest, cycleHealth)
    }

    function finishCycle(latestResp, healthResp) {
        const previous = psuState
        status = Api.classify({latest: latestResp, health: healthResp,
                               nowUtc: Date.now() / 1000, intervalSeconds: intervalSeconds})
        cycleLatest = null
        cycleHealth = null
        cycleSerial += 1
        notifyState()

        if (psuState === Api.STATE_NO_SERVICE) {
            activeEvents = []
            session = Api.parseSessionCurrent(null)
            return
        }
        const nowMs = Date.now()
        if (!version.valid || previous === Api.STATE_NO_SERVICE || previous === Api.STATE_UNKNOWN) {
            request("version", "version", function(resp) {
                const r = Api.interpretResponse(resp)
                root.version = r.kind === "ok" ? Api.parseVersion(r.data)
                                               : {valid: false, revision: NaN, daemon: ""}
            })
        }
        if (nowMs >= energyRefreshMs) {
            energyRefreshMs = nowMs + 60000
            request("energyToday", "energy/today", function(resp) {
                const r = Api.interpretResponse(resp)
                root.energyToday = r.kind === "ok" ? Api.parseEnergy(r.data) : {kwh: NaN, input: false}
            })
            request("energyTotal", "energy/total", function(resp) {
                const r = Api.interpretResponse(resp)
                root.energyTotal = r.kind === "ok" ? Api.parseEnergy(r.data) : {kwh: NaN, input: false}
            })
        }
        // Events: active ones in the full view and the source of notifications.
        if (eventsSupported && nowMs >= eventsRefreshMs)
            requestEvents()
        if (sessionControls && sessionsSupported && nowMs >= sessionRefreshMs && !sessionBusy)
            requestSession()
    }

    onBaseUrlChanged: {
        // The address changed in the configuration: start from scratch.
        abortAll()
        healthSupported = true
        version = {valid: false, revision: NaN, daemon: ""}
        energyToday = {kwh: NaN, input: false}
        energyTotal = {kwh: NaN, input: false}
        activeEvents = []
        session = Api.parseSessionCurrent(null)
        notifierState = Notifier.createState()
        status = Api.classify(null)
        refreshNow()
    }

    // A missing org.kde.notification module disables only notifications.
    Loader {
        id: notificationLoader
        source: "NotificationSender.qml"
        onStatusChanged: if (status === Loader.Error)
            console.warn("MSI PSU: org.kde.notification unavailable, notifications disabled")
    }

    onSessionControlsChanged: sessionRefreshMs = 0

    Timer {
        interval: root.intervalSeconds * 1000
        repeat: true
        running: true
        triggeredOnStart: true
        onTriggered: root.poll()
    }

    Component.onDestruction: {
        cycleSerial += 1
        abortAll()
    }
}
