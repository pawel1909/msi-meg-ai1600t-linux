import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kcmutils as KCM
import org.kde.kirigami as Kirigami

import "ApiClient.js" as Api
import "Notifier.js" as Notifier

// Configuration page. Every widget instance has its own configuration
// (Plasma stores it per applet), so two widgets can show different
// parameters or use different API addresses.
KCM.SimpleKCM {
    id: page

    property alias cfg_apiUrl: apiUrlField.text
    property alias cfg_refreshInterval: intervalSpin.value
    property string cfg_compactParameter
    property var cfg_fullParameters
    property string cfg_clickAction
    property alias cfg_compactStateText: stateTextCheck.checked
    // Notifications and sessions
    property alias cfg_notifyEnabled: notifyCheck.checked
    property alias cfg_notifyEvents: notifyEventsCheck.checked
    property string cfg_notifyMinLevel
    property alias cfg_notifyCommunication: notifyCommCheck.checked
    property alias cfg_notifyService: notifyServiceCheck.checked
    property alias cfg_notifyCooldownSeconds: cooldownSpin.value
    property alias cfg_quietHoursEnabled: quietCheck.checked
    property alias cfg_quietHoursStart: quietStartField.text
    property alias cfg_quietHoursEnd: quietEndField.text
    property alias cfg_quietHoursAllowCritical: quietCriticalCheck.checked
    property alias cfg_sessionControls: sessionCheck.checked
    property string cfg_sessionProfile

    readonly property var urlCheck: Api.normalizeBaseUrl(apiUrlField.text)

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

    function parameterModel() {
        const out = []
        for (let i = 0; i < Api.PARAMETERS.length; ++i)
            out.push({value: Api.PARAMETERS[i].id,
                      text: parameterLabel(Api.PARAMETERS[i].id) + " (" + Api.PARAMETERS[i].unit + ")"})
        return out
    }

    function fieldSelected(id) {
        return Api.sanitizeFields(cfg_fullParameters).indexOf(id) >= 0
    }

    function setField(id, on) {
        const current = Api.sanitizeFields(cfg_fullParameters)
        const out = []
        // Tile order = order of the parameter catalogue.
        for (let i = 0; i < Api.PARAMETERS.length; ++i) {
            const pid = Api.PARAMETERS[i].id
            const selected = pid === id ? on : current.indexOf(pid) >= 0
            if (selected)
                out.push(pid)
        }
        cfg_fullParameters = out.length > 0 ? out : [Api.DEFAULT_COMPACT_PARAMETER]
    }

    Kirigami.FormLayout {
        QQC2.TextField {
            id: apiUrlField
            Kirigami.FormData.label: i18n("psud API address:")
            placeholderText: Api.DEFAULT_BASE_URL
            Layout.preferredWidth: Kirigami.Units.gridUnit * 16
            inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase
        }

        QQC2.Label {
            Layout.preferredWidth: Kirigami.Units.gridUnit * 16
            wrapMode: Text.Wrap
            font: Kirigami.Theme.smallFont
            visible: text.length > 0
            text: {
                if (!page.urlCheck.ok)
                    return i18n("Invalid address. Use the form http://127.0.0.1:9187 (no path). The default address will be used.")
                if (!page.urlCheck.loopback)
                    return i18n("Not a local address. psud accepts only 127.0.0.1, localhost or [::1] unless started with --allow-non-loopback.")
                return ""
            }
        }

        QQC2.SpinBox {
            id: intervalSpin
            Kirigami.FormData.label: i18n("Refresh every:")
            from: Api.MIN_INTERVAL_SECONDS
            to: Api.MAX_INTERVAL_SECONDS
            textFromValue: (value) => i18np("%1 second", "%1 seconds", value)
            valueFromText: (text) => parseInt(text)
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.ComboBox {
            id: compactCombo
            Kirigami.FormData.label: i18n("Shown on the panel:")
            textRole: "text"
            valueRole: "value"
            model: page.parameterModel()
            Component.onCompleted: currentIndex = Math.max(0, indexOfValue(page.cfg_compactParameter))
            onActivated: page.cfg_compactParameter = currentValue
        }

        QQC2.CheckBox {
            id: stateTextCheck
            text: i18n("Show state name next to the value when there is a problem")
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        ColumnLayout {
            Kirigami.FormData.label: i18n("Tiles in the popup:")
            spacing: 0

            Repeater {
                model: Api.PARAMETERS

                delegate: QQC2.CheckBox {
                    required property var modelData
                    text: page.parameterLabel(modelData.id)
                    checked: page.fieldSelected(modelData.id)
                    onToggled: page.setField(modelData.id, checked)
                }
            }
        }

        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.RadioButton {
            Kirigami.FormData.label: i18n("Left click on the panel:")
            text: i18n("Open MSI PSU Monitor")
            checked: page.cfg_clickAction !== "popup"
            onToggled: if (checked) page.cfg_clickAction = "app"
        }

        QQC2.RadioButton {
            text: i18n("Show the popup with details")
            checked: page.cfg_clickAction === "popup"
            onToggled: if (checked) page.cfg_clickAction = "popup"
        }

        QQC2.Label {
            Layout.preferredWidth: Kirigami.Units.gridUnit * 16
            wrapMode: Text.Wrap
            font: Kirigami.Theme.smallFont
            opacity: 0.7
            text: i18n("Middle click refreshes immediately. Both actions are also in the right-click menu.")
        }

        // ------------------------------------------------ notifications
        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.CheckBox {
            id: notifyCheck
            Kirigami.FormData.label: i18n("Notifications:")
            text: i18n("Show desktop notifications")
        }

        QQC2.CheckBox {
            id: notifyEventsCheck
            enabled: notifyCheck.checked
            text: i18n("New psud events")
        }

        QQC2.ComboBox {
            id: levelCombo
            Kirigami.FormData.label: i18n("Minimum event level:")
            enabled: notifyCheck.checked && notifyEventsCheck.checked
            textRole: "text"
            valueRole: "value"
            model: [{value: "info", text: i18n("Information")},
                    {value: "warning", text: i18n("Warning")},
                    {value: "critical", text: i18n("Critical")}]
            Component.onCompleted: currentIndex = Math.max(0, indexOfValue(page.cfg_notifyMinLevel))
            onActivated: page.cfg_notifyMinLevel = currentValue
        }

        QQC2.CheckBox {
            id: notifyCommCheck
            enabled: notifyCheck.checked
            text: i18n("PSU connection lost and restored")
        }

        QQC2.CheckBox {
            id: notifyServiceCheck
            enabled: notifyCheck.checked
            text: i18n("psud not responding for over %1 s", Notifier.SERVICE_DOWN_SECONDS)
        }

        QQC2.SpinBox {
            id: cooldownSpin
            Kirigami.FormData.label: i18n("At most one per type every:")
            enabled: notifyCheck.checked
            from: Notifier.MIN_COOLDOWN_SECONDS
            to: Notifier.MAX_COOLDOWN_SECONDS
            stepSize: 30
            textFromValue: (value) => i18np("%1 second", "%1 seconds", value)
            valueFromText: (text) => parseInt(text)
        }

        QQC2.CheckBox {
            id: quietCheck
            Kirigami.FormData.label: i18n("Quiet hours:")
            enabled: notifyCheck.checked
            text: i18n("Do not notify between")
        }

        RowLayout {
            enabled: notifyCheck.checked && quietCheck.checked

            QQC2.TextField {
                id: quietStartField
                placeholderText: "22:00"
                inputMask: "99:99"
                Layout.preferredWidth: Kirigami.Units.gridUnit * 4
            }
            QQC2.Label {
                text: i18n("and")
            }
            QQC2.TextField {
                id: quietEndField
                placeholderText: "07:00"
                inputMask: "99:99"
                Layout.preferredWidth: Kirigami.Units.gridUnit * 4
            }
        }

        QQC2.CheckBox {
            id: quietCriticalCheck
            enabled: notifyCheck.checked && quietCheck.checked
            text: i18n("Critical notifications ignore quiet hours")
        }

        QQC2.Label {
            Layout.preferredWidth: Kirigami.Units.gridUnit * 16
            wrapMode: Text.Wrap
            font: Kirigami.Theme.smallFont
            opacity: 0.7
            text: i18n("Each widget instance notifies separately; enable notifications in one widget only. Plasma's Do Not Disturb mode also applies.")
        }

        // ------------------------------------------------------ sessions
        Item {
            Kirigami.FormData.isSection: true
        }

        QQC2.CheckBox {
            id: sessionCheck
            Kirigami.FormData.label: i18n("Measurement sessions:")
            text: i18n("Show start/stop button in the popup")
        }

        QQC2.ComboBox {
            id: profileCombo
            Kirigami.FormData.label: i18n("Profile of new sessions:")
            enabled: sessionCheck.checked
            textRole: "text"
            valueRole: "value"
            model: Api.SESSION_PROFILES.map((p) => ({value: p, text: page.profileText(p)}))
            Component.onCompleted: currentIndex = Math.max(0, indexOfValue(page.cfg_sessionProfile))
            onActivated: page.cfg_sessionProfile = currentValue
        }

        QQC2.Label {
            Layout.preferredWidth: Kirigami.Units.gridUnit * 16
            wrapMode: Text.Wrap
            font: Kirigami.Theme.smallFont
            opacity: 0.7
            text: i18n("Starting or stopping a session is the only change the widget makes in psud (requires psud 1.8.0 without --api-read-only).")
        }
    }
}
