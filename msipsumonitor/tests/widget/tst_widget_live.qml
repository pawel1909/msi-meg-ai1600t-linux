import QtQuick
import QtTest
import org.kde.plasma.plasmoid
import org.kde.notification

import "testconfig.js" as Cfg

// Test of the real main.qml/CompactRepresentation/FullRepresentation on
// Plasma stubs: XHR polling, the six states, configuration,
// clicks, screenshots. Run only by run-live-tests.py.
TestCase {
    id: tc
    name: "WidgetLive"
    when: windowShown
    visible: true
    width: 640
    height: 480

    property var widget: null

    // Replacements for KLocalizedContext (in Plasma the shell provides i18n).
    function fill(text, args) {
        let out = text
        for (let i = 0; i < args.length; ++i)
            out = out.replace("%" + (i + 1), String(args[i]))
        return out
    }
    function i18n(text) {
        const t = Cfg.TR[text]
        return fill(typeof t === "string" ? t : text, Array.prototype.slice.call(arguments, 1))
    }
    function i18np(one, many, n) {
        const forms = Cfg.TR[one]
        let text = n === 1 ? one : many
        if (forms && typeof forms === "object") {
            // Polish plural forms (as Plural-Forms in pl.po).
            const idx = n === 1 ? 0 : (n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 10 || n % 100 >= 20)) ? 1 : 2
            text = forms[idx]
        }
        return fill(text, Array.prototype.slice.call(arguments, 2))
    }
    property var visited: []

    Component {
        id: holder
        Rectangle {
            color: "#eff0f1"
        }
    }

    function control(path) {
        let done = false
        const x = new XMLHttpRequest()
        x.onreadystatechange = function() { if (x.readyState === XMLHttpRequest.DONE) done = true }
        x.open("GET", Cfg.FAKE_URL + path)
        x.send()
        tryVerify(function() { return done }, 3000)
    }

    function setMode(m) {
        control("/_control/mode?m=" + m)
    }

    function createWidget(url) {
        Plasmoid.configuration.apiUrl = url
        Plasmoid.configuration.refreshInterval = 1
        Plasmoid.formFactor = 2
        const c = Qt.createComponent("ui/main.qml")
        if (c.status !== Component.Ready)
            fail(c.errorString())
        const w = c.createObject(tc)
        verify(w !== null)
        w.psuStateChanged.connect(function() { tc.visited.push(w.psuState) })
        return w
    }

    function shot(name, rep, w, h, formFactor) {
        if (Cfg.SHOTS.length === 0)
            return
        Plasmoid.formFactor = formFactor === undefined ? 2 : formFactor
        const bg = holder.createObject(tc, {width: w, height: h})
        const item = rep.createObject(bg, {widget: widget})
        item.width = Qt.binding(function() { return bg.width })
        item.height = Qt.binding(function() { return bg.height })
        if (w <= 0) bg.width = Qt.binding(function() { return Math.max(item.implicitWidth, 40) })
        if (h <= 0) bg.height = Qt.binding(function() { return item.implicitHeight })
        wait(50)
        waitForRendering(bg)
        let saved = false
        bg.grabToImage(function(r) { saved = r.saveToFile(Cfg.SHOTS + "/" + name + ".png") })
        tryVerify(function() { return saved }, 3000, "zrzut " + name)
        bg.destroy()
        Plasmoid.formFactor = 2
    }

    function shotsFor(state) {
        shot("compact-" + state, widget.compactRepresentation, 0, 26)
        shot("compact-vertical-" + state, widget.compactRepresentation, 44, 0, 3)
        shot("full-" + state, widget.fullRepresentation, 360, 0)
    }

    // ----------------------------------------------- live psud (simulator)
    function test_00_live_psud() {
        if (Cfg.PSUD_URL.length === 0)
            skip("no --psud")
        widget = createWidget(Cfg.PSUD_URL)
        visited = []
        tryCompare(widget, "psuState", "ok", 8000)
        compare(widget.status.latest.source, "simulated")
        compare(widget.parameterValue("power"), "412 W")
        tryCompare(widget, "psuState", "warning", 15000)
        compare(widget.status.reason, "bad_quality")
        tryCompare(widget, "psuState", "disconnected", 15000)
        tryCompare(widget, "psuState", "ok", 25000)
        compare(widget.parameterValue("power"), "380 W")
        tryVerify(function() { return widget.version.valid }, 5000)
        verify(widget.version.daemon.length > 0)
        tryVerify(function() { return widget.toolTipSubText.indexOf("380 W") >= 0 }, 3000)
        // Session writes through a real psud (CSRF: X-PSU-Client,
        // Content-Type with a charset added by Qt, no Origin).
        if (widget.sessionsSupported) {
            Plasmoid.configuration.sessionControls = true
            tryVerify(function() { return widget.session.valid }, 15000)
            compare(widget.session.writable, true)
            widget.startSession()
            tryVerify(function() { return widget.session.active }, 15000)
            compare(widget.sessionError, "")
            widget.stopSession()
            tryVerify(function() { return !widget.session.active && !widget.sessionBusy }, 15000)
            compare(widget.sessionError, "")
            Plasmoid.configuration.sessionControls = false
            console.log("session start/stop through psud", widget.version.daemon, ": OK")
        } else {
            console.log("psud", widget.version.daemon, "without the session API: start/stop skipped")
        }
        control("/_control/stop-psud")
        tryCompare(widget, "psuState", "no_service", 10000)
        console.log("stany psud:", JSON.stringify(visited))
        widget.destroy()
        widget = null
    }

    // ---------------------------------------- fake API: all states
    function test_01_ok_and_tooltip() {
        setMode("ok")
        widget = createWidget(Cfg.FAKE_URL)
        tryCompare(widget, "psuState", "ok", 5000)
        const dp = widget.decimalPoint
        compare(widget.parameterValue("power"), "412 W")
        compare(widget.parameterValue("temperature"), "41" + dp + "5 °C")
        if (Cfg.LANG === "en")
            tryCompare(widget, "toolTipMainText", "MSI PSU: Normal", 2000)
        else
            tryCompare(widget, "toolTipMainText", "Zasilacz MSI: Normalny", 2000)
        tryVerify(function() { return widget.parameterValue("energyToday") === "2" + dp + "31 kWh" }, 3000)
        verify(widget.toolTipSubText.indexOf("412 W") >= 0)
        verify(widget.toolTipSubText.indexOf(i18n("Energy today: %1", "")) >= 0)
        verify(widget.toolTipSubText.indexOf(i18n("Source: simulator (not real PSU data)")) >= 0)
        tryCompare(widget.version, "daemon", "1.4.0-fake", 3000)
        shotsFor("ok")
    }

    function test_02_warning() {
        setMode("warning")
        tryCompare(widget, "psuState", "warning", 5000)
        compare(widget.status.reason, "bad_quality")
        compare(widget.parameterValue("power"), "412 W")
        shotsFor("warning")
    }

    function test_03_stale() {
        setMode("stale")
        tryCompare(widget, "psuState", "stale", 5000)
        compare(widget.status.ageSeconds, 40)
        verify(widget.reasonText(widget.status).indexOf("40 s") >= 0)
        compare(widget.parameterValue("power"), "412 W")
        shotsFor("stale")
    }

    function test_04_disconnected() {
        setMode("disconnected")
        tryCompare(widget, "psuState", "disconnected", 5000)
        compare(widget.parameterValue("power"), "-- W")
        verify(widget.reasonText(widget.status).indexOf("PSU_ERR_NOT_FOUND") >= 0)
        // Energy from the database stays visible with the PSU disconnected.
        verify(widget.parameterValue("energyToday").indexOf("kWh") > 0)
        verify(widget.parameterValue("energyToday").indexOf("--") < 0)
        shotsFor("disconnected")
    }

    function test_05_error_database() {
        setMode("error")
        tryCompare(widget, "psuState", "error", 5000)
        compare(widget.status.reason, "database")
        shotsFor("error")
    }

    function test_06_error_forbidden_and_badjson() {
        setMode("forbidden")
        tryVerify(function() { return widget.status.reason === "host_forbidden" }, 5000)
        compare(widget.psuState, "error")
        setMode("badjson")
        tryVerify(function() { return widget.status.reason === "bad_response" }, 5000)
    }

    function test_07_old_psud_without_health() {
        setMode("old")
        tryCompare(widget, "psuState", "ok", 5000)
        tryCompare(widget, "healthSupported", false, 5000)
        compare(widget.parameterValue("power"), "412 W")
    }

    function test_08_timeout_is_no_service() {
        setMode("hang")
        tryCompare(widget, "psuState", "no_service", 10000)
        compare(widget.status.reason, "unreachable")
        setMode("ok")
        tryCompare(widget, "psuState", "ok", 10000)
    }

    function test_09_no_service_closed_port_and_url_change() {
        // Port 9 (discard) on 127.0.0.1 is closed in the test environment.
        Plasmoid.configuration.apiUrl = "http://127.0.0.1:9"
        tryCompare(widget, "psuState", "no_service", 5000)
        compare(widget.parameterValue("power"), "-- W")
        compare(widget.parameterValue("energyToday"), "-- kWh")
        shotsFor("no_service")
        Plasmoid.configuration.apiUrl = Cfg.FAKE_URL + "/"
        tryCompare(widget, "psuState", "ok", 5000)
    }

    function test_10_config_compact_parameter_and_fields() {
        Plasmoid.configuration.compactParameter = "temperature"
        compare(widget.compactParameter, "temperature")
        Plasmoid.configuration.compactParameter = "bogus"
        compare(widget.compactParameter, "power")
        Plasmoid.configuration.fullParameters = ["fan", "v12", "nope"]
        compare(widget.fullParameters, ["fan", "v12"])
        Plasmoid.configuration.fullParameters = ["power", "efficiency", "temperature", "fan", "v12", "i12", "energyToday", "energyTotal"]
        Plasmoid.configuration.compactParameter = "power"
        Plasmoid.configuration.refreshInterval = 50
        compare(widget.intervalSeconds, 10)
        Plasmoid.configuration.refreshInterval = 1
    }

    function test_11_click_popup_mode() {
        Plasmoid.configuration.clickAction = "popup"
        const bg = holder.createObject(tc, {width: 80, height: 26})
        const item = widget.compactRepresentation.createObject(bg, {widget: widget})
        item.anchors.fill = bg
        waitForRendering(bg)
        widget.expanded = false
        mouseClick(item)
        compare(widget.expanded, true)
        mouseClick(item)
        compare(widget.expanded, false)
        bg.destroy()
        Plasmoid.configuration.clickAction = "app"
    }

    function test_12_compact_state_text_option() {
        Plasmoid.configuration.compactStateText = true
        setMode("disconnected")
        tryCompare(widget, "psuState", "disconnected", 5000)
        shot("compact-with-text-disconnected", widget.compactRepresentation, 0, 26)
        Plasmoid.configuration.compactStateText = false
        setMode("ok")
        tryCompare(widget, "psuState", "ok", 5000)
    }

    // ------------------------------------- notifications and sessions
    function fetchJson(path) {
        let result = null
        const x = new XMLHttpRequest()
        x.onreadystatechange = function() {
            if (x.readyState === XMLHttpRequest.DONE)
                result = JSON.parse(x.responseText)
        }
        x.open("GET", Cfg.FAKE_URL + path)
        x.send()
        tryVerify(function() { return result !== null }, 3000)
        return result
    }

    function test_13_event_notifications_psud_180() {
        setMode("ok")
        control("/_control/rev?r=7")
        control("/_control/add-event?level=critical")   // before the start: baseline only
        if (widget !== null)
            widget.destroy()
        NotificationLog.clear()
        widget = createWidget(Cfg.FAKE_URL)
        tryCompare(widget, "psuState", "ok", 5000)
        tryVerify(function() { return widget.eventsSupported }, 5000)
        tryVerify(function() { return widget.activeEvents.length === 1 }, 5000)
        compare(widget.notificationsAvailable, true)
        compare(NotificationLog.entries.length, 0)
        // A new warning event -> one notification.
        control("/_control/add-event?level=warning")
        widget.refreshNow()
        tryVerify(function() { return NotificationLog.entries.length === 1 }, 5000)
        const n = NotificationLog.entries[0]
        compare(n.componentName, "plasma_workspace")
        compare(n.eventId, "notification")
        compare(n.urgency, Notification.NormalUrgency)
        verify(n.text.indexOf("test 2") >= 0)
        // Storm: 20 more within the cooldown -> nothing else.
        for (let i = 0; i < 20; ++i)
            control("/_control/add-event?level=critical")
        widget.refreshNow()
        tryVerify(function() { return widget.activeEvents.length === 22 }, 5000)
        wait(1500)
        compare(NotificationLog.entries.length, 1)
        compare(widget.sentNotifications.length, 1)
        // Info below the level does not notify even with another type.
        control("/_control/add-event?level=info&type=statistical")
        widget.refreshNow()
        wait(1500)
        compare(NotificationLog.entries.length, 1)
        shot("full-events", widget.fullRepresentation, 360, 0)
    }

    function test_14_communication_notification() {
        NotificationLog.clear()
        setMode("disconnected")
        tryCompare(widget, "psuState", "disconnected", 5000)
        tryVerify(function() { return NotificationLog.entries.length === 1 }, 3000)
        compare(NotificationLog.entries[0].iconName, "network-disconnect")
        setMode("ok")
        tryCompare(widget, "psuState", "ok", 5000)
        tryVerify(function() { return NotificationLog.entries.length === 2 }, 3000)
        compare(widget.sentNotifications[widget.sentNotifications.length - 1].kind, "comm_restored")
    }

    function test_15_session_start_stop() {
        Plasmoid.configuration.sessionControls = true
        Plasmoid.configuration.sessionProfile = "gaming"
        tryVerify(function() { return widget.session.valid }, 5000)
        compare(widget.session.active, false)
        compare(widget.session.writable, true)
        shot("full-session-idle", widget.fullRepresentation, 360, 0)
        widget.startSession()
        tryVerify(function() { return widget.session.active }, 5000)
        compare(widget.session.profile, "gaming")
        compare(widget.sessionError, "")
        shot("full-session-active", widget.fullRepresentation, 360, 0)
        // Second attempt: psud answers 409; XMLHttpRequest in Qt 6 then gives
        // status 0, so the widget shows a generic message and refreshes the state.
        widget.startSession()
        tryVerify(function() { return widget.sessionError.length > 0 && !widget.sessionBusy }, 5000)
        verify(widget.sessionError.indexOf(i18n("no response, or the session was already started or stopped elsewhere")) >= 0
               || widget.sessionError.indexOf("already active") >= 0, widget.sessionError)
        verify(widget.session.active)
        widget.stopSession()
        tryVerify(function() { return !widget.session.active && !widget.sessionBusy }, 5000)
        compare(widget.sessionError, "")
        const posts = fetchJson("/_control/posts").posts
        compare(posts.length, 3)
        for (let i = 0; i < posts.length; ++i) {
            compare(posts[i].client, "plasma-widget")
            // Qt appends ";charset=UTF-8"; psud accepts it (test_api_sessions).
            verify(posts[i].content_type.indexOf("application/json") === 0, posts[i].content_type)
            compare(posts[i].origin, null)
        }
        compare(posts[0].path, "/api/v1/sessions/start")
        compare(JSON.parse(posts[0].body).profile, "gaming")
        compare(posts[2].path, "/api/v1/sessions/stop")
        Plasmoid.configuration.sessionControls = false
        control("/_control/rev?r=3")
    }

    function cleanupTestCase() {
        if (widget !== null)
            widget.destroy()
    }
}
