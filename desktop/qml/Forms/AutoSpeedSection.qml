import QtQuick
import Imago

// The payload's own "slower as the zoom grows", from its web page. While on, the app's zoom
// compensation stands aside (AppModel::joystickZoom), so the two never add up.
FormSection {
    id: root

    readonly property bool known: App.gimbal.autoSpeed >= 0
    readonly property bool asking: App.autoSpeedAsked >= 0

    header: "Auto Speed (payload web settings)"
    footer: known ? "The payload slows the gimbal down as you zoom in, for every app and stick that moves it. While it is on, this app's Zoom compensation is off, so the two do not add up."
                  : "Read from the payload's web page every 30 s: it needs the payload IP in the connection profile."
    SwitchRow {
        title: "Auto Speed"
        enabled: root.known && !root.asking
        busy: root.asking
        checked: (root.asking ? App.autoSpeedAsked : App.gimbal.autoSpeed) === 1
        onToggled: on => App.setAutoSpeed(on)
    }
}
