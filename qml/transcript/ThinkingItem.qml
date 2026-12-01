import QtQuick
import Orchestrator

TxRow {
    id: it
    required property string itemId
    required property string text
    required property bool streaming
    readonly property string key: (agent ? agent.id : "") + ":" + itemId
    readonly property bool open: Store.isExpanded(key, false)
    padTop: 6
    padBottom: 6
    gutterIcon: "lightbulb"
    gutterTint: Theme.textMuted
    gutterOffset: 0

    MouseArea {
        id: head
        width: parent.width
        height: 24
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: Store.setExpanded(it.key, !it.open)
        Row {
            id: headRow
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6
            Text {
                text: it.streaming ? "Thinking…" : "Thought"
                color: head.containsMouse ? Theme.text : Theme.textMuted
                font.pixelSize: 13
                font.weight: Font.DemiBold
                anchors.verticalCenter: parent.verticalCenter
            }
            Icon {
                name: "chevron-right"
                size: 13
                color: Theme.textFaint
                rotation: it.open ? 90 : 0
                anchors.verticalCenter: parent.verticalCenter
                Behavior on rotation { NumberAnimation { duration: Theme.dur } }
            }
        }
        Text {
            visible: !it.open
            anchors.left: headRow.right
            anchors.leftMargin: 8
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            text: Fmt.oneLine(it.text)
            color: Theme.textFaint
            font.pixelSize: 13
            font.italic: true
            elide: Text.ElideRight
        }
    }

    Item {
        visible: it.open
        width: parent.width
        height: visible ? md.implicitHeight + 4 : 0
        Rectangle {
            width: 2
            height: parent.height
            radius: Theme.rad(1)
            color: Theme.border
        }
        MarkdownView {
            id: md
            x: 14
            width: parent.width - 14
            markdown: it.text
            textColor: Theme.textMuted
        }
    }
}
