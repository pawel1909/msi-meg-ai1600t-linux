import QtQuick
import org.kde.notification

// Sends a notification through KNotification (KF6, module
// org.kde.notification). The file is loaded by a Loader in main.qml, so a
// missing module (e.g. older KF) disables only notifications, not the widget.
// The "notification" event of the "plasma_workspace" component is the generic
// Plasma notification: it works without our own .notifyrc file and the user
// can mute it in System Settings -> Notifications.
Item {
    id: sender
    visible: false

    property Component template: Component {
        Notification {
            componentName: "plasma_workspace"
            eventId: "notification"
            autoDelete: true
        }
    }

    // urgency: "low" | "normal" | "high" (Notifier.urgencyName)
    function send(title, text, iconName, urgency) {
        const n = template.createObject(sender, {
            title: title,
            text: text,
            iconName: iconName,
            urgency: urgency === "high" ? Notification.HighUrgency
                   : urgency === "low" ? Notification.LowUrgency
                   : Notification.NormalUrgency
        })
        if (n === null)
            return false
        n.sendEvent()
        return true
    }
}
