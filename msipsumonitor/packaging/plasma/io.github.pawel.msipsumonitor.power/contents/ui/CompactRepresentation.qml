import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import org.kde.plasma.components as PlasmaComponents
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.plasmoid

import "ApiClient.js" as Api

// Panel view: value of the selected parameter + state marker.
// The marker (an icon with a different shape per state) appears only when
// there is a problem, so in the normal state the widget looks like 1.0.4.
// Explicit sizes and Layout.* - a lesson from 1.0.3 (the Plasma 6.7 panel
// collapsed a representation without them into an empty field).
MouseArea {
    id: compact

    property var widget

    readonly property bool vertical: Plasmoid.formFactor === PlasmaCore.Types.Vertical
    readonly property string psuState: widget ? widget.psuState : Api.STATE_UNKNOWN
    readonly property bool problem: psuState !== Api.STATE_OK
    readonly property bool dimmed: psuState === Api.STATE_STALE || psuState === Api.STATE_UNKNOWN
    readonly property string valueText: widget ? widget.parameterValue(widget.compactParameter) : "--"
    readonly property string iconName: Api.STATE_ICONS[psuState] || ""
    readonly property int markSize: Math.max(Kirigami.Units.iconSizes.small,
        Math.min(Kirigami.Units.iconSizes.smallMedium, Math.round((vertical ? width : height) * 0.6)))

    implicitWidth: vertical ? Kirigami.Units.gridUnit * 2 : Math.max(Kirigami.Units.gridUnit * 3, row.implicitWidth + Kirigami.Units.smallSpacing * 2)
    implicitHeight: vertical ? column.implicitHeight + Kirigami.Units.smallSpacing * 2 : Kirigami.Units.gridUnit

    Layout.minimumWidth: vertical ? 0 : implicitWidth
    Layout.preferredWidth: implicitWidth
    Layout.minimumHeight: vertical ? implicitHeight : 0
    Layout.preferredHeight: implicitHeight

    acceptedButtons: Qt.LeftButton | Qt.MiddleButton
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor

    Accessible.role: Accessible.Button
    Accessible.name: widget ? i18n("%1: %2, %3", widget.parameterLabel(widget.compactParameter),
                                   valueText, widget.stateText(psuState)) : ""

    onClicked: (mouse) => {
        if (!widget)
            return
        if (mouse.button === Qt.MiddleButton) {
            widget.refreshNow()
        } else if (widget.clickOpensApplication) {
            widget.launchApplication()
        } else {
            widget.expanded = !widget.expanded
        }
    }

    // Panel poziomy i pulpit: [znacznik] 412 W [opis stanu]
    RowLayout {
        id: row
        visible: !compact.vertical
        anchors.centerIn: parent
        spacing: Kirigami.Units.smallSpacing

        Kirigami.Icon {
            visible: compact.problem && compact.iconName.length > 0
            source: compact.iconName
            fallback: "emblem-important"
            Layout.preferredWidth: compact.markSize
            Layout.preferredHeight: compact.markSize
        }

        PlasmaComponents.Label {
            text: compact.valueText
            font.weight: Font.DemiBold
            font.italic: compact.dimmed
            opacity: compact.dimmed ? 0.6 : 1.0
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }

        PlasmaComponents.Label {
            visible: compact.problem && compact.widget !== undefined && compact.widget.compactStateText
            text: compact.widget ? compact.widget.stateText(compact.psuState) : ""
            opacity: 0.8
            font: Kirigami.Theme.smallFont
            verticalAlignment: Text.AlignVCenter
        }
    }

    // Vertical panel: marker above the value, number scaled to the width.
    ColumnLayout {
        id: column
        visible: compact.vertical
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: 0

        Kirigami.Icon {
            visible: compact.problem && compact.iconName.length > 0
            source: compact.iconName
            fallback: "emblem-important"
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: compact.markSize
            Layout.preferredHeight: compact.markSize
        }

        PlasmaComponents.Label {
            Layout.fillWidth: true
            text: compact.valueText.replace(" ", "\n")
            font.weight: Font.DemiBold
            font.italic: compact.dimmed
            opacity: compact.dimmed ? 0.6 : 1.0
            horizontalAlignment: Text.AlignHCenter
            fontSizeMode: Text.HorizontalFit
            minimumPointSize: Kirigami.Theme.smallFont.pointSize
            wrapMode: Text.NoWrap
        }
    }
}
