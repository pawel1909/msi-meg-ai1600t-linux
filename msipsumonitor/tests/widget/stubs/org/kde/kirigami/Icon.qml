import QtQuick
// Icon stub: a frame with the icon name (the Breeze theme is not available in tests).
Rectangle {
    property string source
    property string fallback
    implicitWidth: 22
    implicitHeight: 22
    color: "transparent"
    border.color: "#7f8c8d"
    radius: 3
    Text {
        anchors.fill: parent
        anchors.margins: 1
        text: parent.source
        font.pixelSize: 6
        wrapMode: Text.WrapAnywhere
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: "#7f8c8d"
    }
}
