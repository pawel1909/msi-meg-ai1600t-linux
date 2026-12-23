pragma Singleton
import QtQuick
// Stub (tests): notifications "sent" by Notification.sendEvent().
QtObject {
    property var entries: []
    function add(entry) {
        entries = entries.concat([entry])
    }
    function clear() {
        entries = []
    }
}
