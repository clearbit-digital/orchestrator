import QtQuick
import Orchestrator

TxRow {
    id: it
    required property string text
    padTop: 8
    padBottom: 8
    gutterIcon: "alert-triangle"
    gutterTint: Theme.danger
    gutterOffset: 6
    turnActions: true

    Rectangle {
        width: parent.width
        height: body.implicitHeight + 22
        radius: Theme.r4
        color: Theme.alpha(Theme.danger, 0.07)
        border.color: Theme.alpha(Theme.danger, 0.35)
        TextEdit {
            id: body
            x: 14
            y: 11
            width: parent.width - 28
            text: it.text
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            color: "#f6c3c3"
            font.pixelSize: 13
            font.family: Theme.fontMono
            selectionColor: Theme.alpha(Theme.danger, 0.4)
        }
    }
}
