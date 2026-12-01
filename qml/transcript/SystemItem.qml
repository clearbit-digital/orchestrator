import QtQuick
import Orchestrator

// A line from the app or the CLI between messages. meta.level "warning" (e.g. Claude Code moved the
// session off its model) makes it an amber box with the CLI's own notice (meta.detail) under it.
TxRow {
    id: it
    required property string text
    required property var meta
    readonly property bool warning: it.meta !== undefined && it.meta !== null && it.meta.level === "warning"
    readonly property string detail: warning && it.meta.detail ? it.meta.detail : ""
    gutter: warning
    gutterIcon: warning ? "alert-triangle" : ""
    gutterTint: Theme.warning
    gutterOffset: 6
    padTop: warning ? 8 : 10
    padBottom: warning ? 8 : 10

    Item {
        visible: !it.warning
        width: parent.width
        height: visible ? 20 : 0
        Rectangle {
            anchors.left: parent.left
            anchors.right: label.left
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            height: 1
            color: Theme.borderSoft
        }
        Row {
            id: label
            anchors.centerIn: parent
            spacing: 6
            width: Math.min(implicitWidth, parent.width - 80)
            Icon { name: "info"; size: 12; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
            Text {
                text: it.text
                color: Theme.textFaint
                font.pixelSize: 12
                elide: Text.ElideRight
                width: Math.min(implicitWidth, label.parent.width - 100)
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        Rectangle {
            anchors.left: label.right
            anchors.leftMargin: 12
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 1
            color: Theme.borderSoft
        }
    }

    Rectangle {
        visible: it.warning
        width: parent.width
        height: visible ? box.implicitHeight + 20 : 0
        radius: Theme.r4
        color: Theme.alpha(Theme.warning, 0.08)
        border.color: Theme.alpha(Theme.warning, 0.35)
        Column {
            id: box
            x: 14
            y: 10
            width: parent.width - 28
            spacing: 6
            TextEdit {
                width: parent.width
                text: it.text
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                color: Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                selectionColor: Theme.alpha(Theme.warning, 0.4)
            }
            TextEdit {
                visible: it.detail !== ""
                width: parent.width
                text: it.detail
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                color: Theme.textMuted
                font.pixelSize: 12
                selectionColor: Theme.alpha(Theme.warning, 0.4)
            }
        }
    }
}
