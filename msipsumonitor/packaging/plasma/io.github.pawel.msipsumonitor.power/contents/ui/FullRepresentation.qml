import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.plasma.components as PlasmaComponents

import "ApiClient.js" as Api

// Full view (popup after a click, or a desktop widget):
//   state header (icon + state name + cause),
//   tiles of the selected parameters,
//   active events (psud >= 1.7.0, at most 3),
//   optionally a measurement session with start and stop (psud >= 1.8.0),
//   footer (sample age, psud version, data source) and buttons.
Item {
    id: full

    property var widget

    readonly property string psuState: widget ? widget.psuState : Api.STATE_UNKNOWN
    readonly property var parameters: widget ? widget.fullParameters : []
    readonly property bool dimmed: psuState === Api.STATE_STALE || psuState === Api.STATE_UNKNOWN
    // Refreshes the session duration once a second (only when visible).
    property int tick: 0

    Timer {
        interval: 1000
        repeat: true
        running: full.visible && full.widget !== undefined && full.widget.session.active
        onTriggered: full.tick += 1
    }

    Layout.minimumWidth: Kirigami.Units.gridUnit * 16
    Layout.preferredWidth: Kirigami.Units.gridUnit * 20
    Layout.minimumHeight: layout.implicitHeight + Kirigami.Units.largeSpacing * 2
    Layout.preferredHeight: Layout.minimumHeight
    implicitWidth: Layout.preferredWidth
    implicitHeight: Layout.preferredHeight

    ColumnLayout {
        id: layout
        anchors.fill: parent
        anchors.margins: Kirigami.Units.largeSpacing
        spacing: Kirigami.Units.largeSpacing

        // ------------------------------------------------------------ stan
        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.largeSpacing

            Kirigami.Icon {
                source: full.psuState === Api.STATE_OK
                    ? "io.github.pawel.msipsumonitor"
                    : (Api.STATE_ICONS[full.psuState] || "io.github.pawel.msipsumonitor")
                fallback: "emblem-important"
                Layout.preferredWidth: Kirigami.Units.iconSizes.medium
                Layout.preferredHeight: Kirigami.Units.iconSizes.medium
                Layout.alignment: Qt.AlignTop
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                Kirigami.Heading {
                    Layout.fillWidth: true
                    level: 3
                    text: full.widget ? full.widget.stateText(full.psuState) : ""
                    elide: Text.ElideRight
                }

                PlasmaComponents.Label {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: full.widget ? full.widget.reasonText(full.widget.status) : ""
                    wrapMode: Text.Wrap
                    opacity: 0.8
                }
            }

            PlasmaComponents.Label {
                visible: full.widget !== undefined && full.widget.status.latest.source === "simulated"
                text: i18n("SIMULATOR")
                font.weight: Font.Bold
                font.pointSize: Kirigami.Theme.smallFont.pointSize
                Layout.alignment: Qt.AlignTop
            }
        }

        // --------------------------------------------------------- kafelki
        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: Kirigami.Units.smallSpacing
            rowSpacing: Kirigami.Units.smallSpacing

            Repeater {
                model: full.parameters

                delegate: Rectangle {
                    required property string modelData

                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    implicitHeight: tile.implicitHeight + Kirigami.Units.smallSpacing * 2
                    radius: Kirigami.Units.cornerRadius
                    color: Qt.rgba(Kirigami.Theme.textColor.r, Kirigami.Theme.textColor.g,
                                   Kirigami.Theme.textColor.b, 0.06)

                    ColumnLayout {
                        id: tile
                        anchors.fill: parent
                        anchors.margins: Kirigami.Units.smallSpacing
                        spacing: 0

                        PlasmaComponents.Label {
                            Layout.fillWidth: true
                            text: full.widget ? full.widget.parameterLabel(modelData) : modelData
                            font: Kirigami.Theme.smallFont
                            opacity: 0.7
                            elide: Text.ElideRight
                        }

                        PlasmaComponents.Label {
                            Layout.fillWidth: true
                            text: full.widget ? full.widget.parameterValue(modelData) : "--"
                            font.weight: Font.DemiBold
                            font.pointSize: Kirigami.Theme.defaultFont.pointSize * 1.25
                            font.italic: full.dimmed && modelData.indexOf("energy") !== 0
                            opacity: full.dimmed && modelData.indexOf("energy") !== 0 ? 0.6 : 1.0
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }

        // ------------------------------------------- active events
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 0
            visible: full.widget !== undefined && full.widget.eventsSupported
                     && full.widget.activeEvents.length > 0

            PlasmaComponents.Label {
                Layout.fillWidth: true
                text: full.widget ? i18np("%1 active event", "%1 active events", full.widget.activeEvents.length) : ""
                font.weight: Font.DemiBold
            }

            Repeater {
                model: full.widget ? full.widget.activeEvents.slice(0, 3) : []

                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing

                    Kirigami.Icon {
                        source: modelData.level === "critical" ? "dialog-error"
                              : modelData.level === "warning" ? "dialog-warning" : "dialog-information"
                        Layout.preferredWidth: Kirigami.Units.iconSizes.small
                        Layout.preferredHeight: Kirigami.Units.iconSizes.small
                    }

                    PlasmaComponents.Label {
                        Layout.fillWidth: true
                        text: typeof modelData.description === "string" && modelData.description.length > 0
                            ? modelData.description : modelData.rule
                        font: Kirigami.Theme.smallFont
                        elide: Text.ElideRight
                    }
                }
            }
        }

        // ------------------------------------------- measurement session
        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing
            visible: full.widget !== undefined && full.widget.sessionControls
                     && full.widget.sessionsSupported && full.widget.session.valid

            PlasmaComponents.Label {
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: {
                    if (!full.widget)
                        return ""
                    const s = full.widget.session
                    if (!s.active)
                        return i18n("Session: %1", full.widget.profileText(full.widget.sessionProfile))
                    const elapsed = Date.now() / 1000 - s.startUtc + full.tick * 0
                    return i18n("Session %1 · %2", full.widget.profileText(s.profile),
                                full.widget.durationText(elapsed))
                }
            }

            PlasmaComponents.Button {
                icon.name: full.widget && full.widget.session.active ? "media-playback-stop" : "media-record"
                text: full.widget && full.widget.session.active ? i18n("Stop") : i18n("Start")
                enabled: full.widget !== undefined && full.widget.session.writable && !full.widget.sessionBusy
                onClicked: full.widget.session.active ? full.widget.stopSession() : full.widget.startSession()
                PlasmaComponents.ToolTip.text: full.widget && !full.widget.session.writable
                    ? i18n("psud runs read-only (--api-read-only).")
                    : (full.widget && full.widget.session.active ? i18n("Stop the measurement session")
                                                                 : i18n("Start a measurement session"))
                PlasmaComponents.ToolTip.visible: hovered
            }
        }

        PlasmaComponents.Label {
            Layout.fillWidth: true
            visible: text.length > 0 && full.widget !== undefined && full.widget.sessionControls
            text: full.widget ? full.widget.sessionError : ""
            wrapMode: Text.Wrap
            font: Kirigami.Theme.smallFont
        }

        // ----------------------------------------------------------- stopka
        PlasmaComponents.Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font: Kirigami.Theme.smallFont
            opacity: 0.7
            text: {
                if (!full.widget)
                    return ""
                const parts = []
                const st = full.widget.status
                if (isFinite(st.ageSeconds))
                    parts.push(i18n("Sample %1", full.widget.ageText(st.ageSeconds)))
                if (full.widget.version.valid && full.widget.version.daemon.length > 0)
                    parts.push(i18n("psud %1", full.widget.version.daemon))
                parts.push(full.widget.baseUrl.replace("http://", ""))
                return parts.join(" · ")
            }
        }

        RowLayout {
            Layout.fillWidth: true

            PlasmaComponents.ToolButton {
                icon.name: "view-refresh"
                text: i18n("Refresh")
                display: QQC2.AbstractButton.IconOnly
                PlasmaComponents.ToolTip.text: text
                PlasmaComponents.ToolTip.visible: hovered
                onClicked: full.widget.refreshNow()
            }

            Item {
                Layout.fillWidth: true
            }

            PlasmaComponents.Button {
                icon.name: "io.github.pawel.msipsumonitor"
                text: i18n("Open monitor")
                onClicked: full.widget.launchApplication()
            }
        }
    }
}
