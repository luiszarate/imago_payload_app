import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Imago

Column {
    id: root

    property string title
    property string valueText
    property real value
    property real from: 0
    property real to: 1
    property real stepSize: 0.01
    property string minLabel
    property string maxLabel
    property string note
    property bool busy: false
    // A word beside the title, such as "No answer".
    property string tag
    readonly property alias pressed: slider.pressed
    signal moved(real value)
    // Let go and left alone a moment.
    signal released()

    width: parent ? parent.width : 0
    leftPadding: 14
    rightPadding: 14
    topPadding: 8
    bottomPadding: 4

    RowLayout {
        width: parent.width - 28
        spacing: 8
        Text { text: root.title; color: Theme.text; font: AppFont.body(15, 600) }
        BusyIndicatorSmall { visible: root.busy }
        Text { visible: root.tag.length > 0; text: root.tag; color: Theme.textTertiary; font: AppFont.body(12, 500) }
        Item { Layout.fillWidth: true }
        Text { text: root.valueText; color: Theme.textSecondary; font: AppFont.figures(14, 600) }
    }
    Text {
        visible: root.note.length > 0
        width: parent.width - 28
        wrapMode: Text.WordWrap
        text: root.note
        color: Theme.textTertiary
        font: AppFont.body(12, 500)
    }
    RowLayout {
        width: parent.width - 28
        spacing: 6
        Text { visible: root.minLabel.length > 0; text: root.minLabel; color: Theme.textSecondary; font: AppFont.body(11, 500) }
        Slider {
            id: slider
            Layout.fillWidth: true
            from: root.from
            to: root.to
            stepSize: root.stepSize
            snapMode: Slider.SnapAlways
            value: root.value
            onMoved: {
                root.moved(value)
                if (!pressed) settled.restart()
            }
            onPressedChanged: pressed ? settled.stop() : settled.restart()
        }
        Text { visible: root.maxLabel.length > 0; text: root.maxLabel; color: Theme.textSecondary; font: AppFont.body(11, 500) }
    }
    Timer {
        id: settled
        interval: 150 // each arrow key is a press of its own: one release for a run of them
        onTriggered: root.released()
    }
}
