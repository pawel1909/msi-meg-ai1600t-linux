pragma Singleton
import QtQuick
QtObject {
    property color textColor: "#232629"
    property color backgroundColor: "#eff0f1"
    property font defaultFont: Qt.font({family: "DejaVu Sans", pointSize: 10})
    property font smallFont: Qt.font({family: "DejaVu Sans", pointSize: 8})
}
