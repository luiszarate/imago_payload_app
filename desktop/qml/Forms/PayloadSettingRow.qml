import QtQuick
import Imago

// One of the payload's settings, as a switch, a menu or a slider. Until the payload answers, it
// shows a dash.
Column {
    id: root

    // One of App.settingsSections()'s settings.
    required property var setting
    property bool divided: false
    readonly property var value: App.cameraValues[setting.id]
    readonly property bool known: value !== undefined
    readonly property bool unanswered: !known && App.unansweredSettings.indexOf(setting.id) >= 0
    readonly property string tag: unanswered ? "No answer" : ""
    readonly property bool reading: !known && !unanswered
    // Unknown: a switch would show Off and could only send On.
    readonly property bool asSwitch: setting.toggle && !unanswered

    width: parent ? parent.width : 0

    function set(value) { App.setCameraSetting(setting.id, setting.title, value) }

    // One the payload holds and we have no name for shows as its number.
    function menuOptions() {
        const named = setting.options.map(o => ({ value: o.value, title: o.label }))
        const unnamed = known && !named.some(o => o.value === value)
        return unnamed ? [{ value: value, title: String(value) }].concat(named) : named
    }

    RowDivider { visible: root.divided }
    SwitchRow {
        visible: root.asSwitch
        title: root.setting.title
        note: root.setting.note
        busy: root.reading
        checked: root.value === root.setting.on
        onToggled: on => root.set(on ? root.setting.on : root.setting.off)
    }
    ChoiceRow {
        visible: !root.asSwitch && !root.setting.range
        title: root.setting.title
        note: root.setting.note
        busy: root.reading
        tag: root.tag
        options: root.menuOptions()
        current: root.value
        onChosen: value => root.set(value)
    }
    SliderRow {
        id: slider
        // Follows the hand and writes to the payload once, when let go.
        property var draft: undefined
        readonly property var shown: draft !== undefined ? draft : root.value

        visible: root.setting.range
        title: root.setting.title
        note: root.setting.note
        busy: root.reading
        tag: root.tag
        from: root.setting.min
        to: Math.max(root.setting.max, root.setting.min + 1)
        stepSize: root.setting.step
        value: shown === undefined ? from : shown
        valueText: shown === undefined ? "—" : shown + (root.setting.unit ? " " + root.setting.unit : "")
        onMoved: value => { giveUp.stop(); draft = Math.round(value) }
        onReleased: {
            if (draft === undefined) return
            root.set(draft)
            giveUp.restart()
        }

        Connections {
            target: root
            function onValueChanged() { if (!slider.pressed) slider.draft = undefined }
        }
        // A refused or unanswered change goes back to what the payload holds.
        Timer {
            id: giveUp
            interval: 4000
            onTriggered: slider.draft = undefined
        }
    }
}
