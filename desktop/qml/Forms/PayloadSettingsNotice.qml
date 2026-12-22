import QtQuick
import QtQuick.Layouts
import Imago

// Above a page's settings when the payload answered none of its reads, instead of endless spinners.
FormSection {
    id: root

    signal readAgain()

    FormRow {
        Text {
            Layout.fillWidth: true
            text: "The payload does not answer when its settings are read, so their current values are unknown. Changing one may still work. Through a forwarded link the answers may not arrive: a Payload IP connection shows them."
            color: Theme.textSecondary
            font: AppFont.body(14, 500)
            wrapMode: Text.WordWrap
        }
    }
    RowDivider {}
    FormRow {
        clickable: true
        onClicked: root.readAgain()
        Text {
            text: "Read again"
            color: Theme.magenta
            font: AppFont.body(15, 600)
        }
    }
}
