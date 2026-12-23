pragma Singleton
import QtQuick
// Stub of the attached Plasmoid object (tests): configuration and formFactor.
QtObject {
    property int formFactor: 2
    property QtObject configuration: QtObject {
        property string apiUrl: "http://127.0.0.1:9187"
        property int refreshInterval: 1
        property string compactParameter: "power"
        property var fullParameters: ["power", "efficiency", "temperature", "fan", "v12", "i12", "energyToday", "energyTotal"]
        property string clickAction: "app"
        property bool compactStateText: false
        property bool notifyEnabled: true
        property bool notifyEvents: true
        property string notifyMinLevel: "warning"
        property bool notifyCommunication: true
        property bool notifyService: true
        property int notifyCooldownSeconds: 300
        property bool quietHoursEnabled: false
        property string quietHoursStart: "22:00"
        property string quietHoursEnd: "07:00"
        property bool quietHoursAllowCritical: true
        property bool sessionControls: false
        property string sessionProfile: "custom"
    }
}
