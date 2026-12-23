import QtQuick
// KNotification stub (KF6 org.kde.notification) for tests: instead of
// sending to Plasma it records the notification in NotificationLog.
QtObject {
    enum Urgency { LowUrgency = 10, NormalUrgency = 50, HighUrgency = 70, CriticalUrgency = 90 }

    property string componentName
    property string eventId
    property string title
    property string text
    property string iconName
    property int urgency: 50
    property int flags: 0
    property bool autoDelete: true

    function sendEvent() {
        NotificationLog.add({componentName: componentName, eventId: eventId, title: title,
                             text: text, iconName: iconName, urgency: urgency})
        if (autoDelete)
            destroy()
    }
}
