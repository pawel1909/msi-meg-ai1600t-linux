# Plasma widget tests

```bash
sh msipsumonitor/tests/widget/run.sh                         # no daemon
sh msipsumonitor/tests/widget/run.sh libpsu-psud/build/psud  # + live psud (simulator)
sh msipsumonitor/tests/widget/run.sh libpsu-psud/build/psud /tmp/shots
```

| File | Checks |
|---|---|
| `tst_apiclient.qml` | `ApiClient.js`: states, bad responses, address, formatting, resume |
| `tst_notifier.qml` | `Notifier.js`: levels, quiet hours, cooldown, event storm |
| `tst_widget_live.qml` | the real widget QML on stand-ins for Plasma |
| `run-live-tests.py` | fake API, psud on the simulator, screenshots |
| `stubs/` | stand-ins for the KDE modules |

Needs Qt 6 `qmltestrunner` with QtQuick, Controls, Layouts and QtTest, `python3`
and `gettext`. The stubs do not reproduce Plasma; the settings page has to be
checked by hand in a real session.
