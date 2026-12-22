import QtQuick
import QtQuick.Layouts
import Imago

// A row that opens a menu of {value, title} options.
FormRow {
    id: root

    property string title
    property string note
    property var options: []
    property var current
    property bool busy: false
    // A word beside the title, such as "No answer".
    property string tag
    signal chosen(var value)

    clickable: true
    onClicked: menu.popup(valueText, 0, valueText.height + 6)

    function titleOf(value) {
        for (const option of options) {
            if (option.value === value) return option.title
        }
        return "—"
    }

    Column {
        Layout.fillWidth: true
        // As in SwitchRow: a long note wraps instead of pushing the value out of the row.
        Layout.preferredWidth: titleRow.implicitWidth
        Row {
            id: titleRow
            spacing: 8
            Text { text: root.title; color: Theme.text; font: AppFont.body(15, 600) }
            BusyIndicatorSmall { visible: root.busy; anchors.verticalCenter: parent.verticalCenter }
            Text {
                visible: root.tag.length > 0
                anchors.verticalCenter: parent.verticalCenter
                text: root.tag
                color: Theme.textTertiary
                font: AppFont.body(12, 500)
            }
        }
        Text {
            visible: root.note.length > 0
            width: parent.width
            text: root.note
            color: Theme.textTertiary
            font: AppFont.body(12, 500)
            wrapMode: Text.WordWrap
        }
    }
    Text {
        id: valueText
        text: root.titleOf(root.current)
        color: Theme.textSecondary
        font: AppFont.body(15, 600)
    }
    Icon {
        name: "unfold_more"
        size: 18
        color: Theme.textTertiary
    }

    CheckMenu {
        id: menu
        options: root.options
        current: root.current
        onChosen: value => root.chosen(value)
    }
}
