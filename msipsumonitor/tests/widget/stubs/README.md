# Stand-ins for Plasma/Kirigami modules

Only for tests outside a Plasma session (`run-live-tests.py`). They imitate the
minimum of `org.kde.plasma.*`, `org.kde.kirigami` and `org.kde.notification`
needed to load the widget. Notifications are recorded in the `NotificationLog`
singleton instead of being sent.
