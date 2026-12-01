import QtQuick
import Orchestrator

// Red/green line diff of an edit (old_string → new_string).
Rectangle {
    id: dv
    property string before
    property string after
    property string path: ""
    property int maxLines: 40
    property bool expanded: false
    readonly property var rows: Ui.diff(before, after)
    readonly property int added: rows.filter(r => r.t === "add").length
    readonly property int removed: rows.filter(r => r.t === "del").length
    readonly property var shownRows: expanded ? rows : rows.slice(0, maxLines)

    implicitHeight: col.implicitHeight
    height: implicitHeight
    radius: Theme.r3
    color: Theme.bgInset
    border.color: Theme.border
    clip: true

    Column {
        id: col
        width: parent.width

        Item {
            width: parent.width
            height: 30
            Row {
                anchors.left: parent.left
                anchors.leftMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8
                Icon { name: "file-pen"; size: 13; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: dv.path !== "" ? App.shortenPath(dv.path) : "diff"
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    font.family: Theme.fontMono
                    elide: Text.ElideMiddle
                    width: Math.min(implicitWidth, dv.width - 150)
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
            Row {
                anchors.right: parent.right
                anchors.rightMargin: 12
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8
                Text { text: "+" + dv.added; color: Theme.success; font.pixelSize: 12; font.family: Theme.fontMono; font.weight: Font.DemiBold }
                Text { text: "−" + dv.removed; color: Theme.danger; font.pixelSize: 12; font.family: Theme.fontMono; font.weight: Font.DemiBold }
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
        }

        Item { width: 1; height: 6 }
        Repeater {
            model: dv.shownRows
            delegate: Rectangle {
                id: line
                required property var modelData
                width: col.width
                height: Math.max(19, txt.implicitHeight + 2)
                color: modelData.t === "add" ? Theme.alpha(Theme.success, 0.11)
                     : modelData.t === "del" ? Theme.alpha(Theme.danger, 0.11) : "transparent"
                Rectangle {
                    visible: line.modelData.t !== "ctx"
                    width: 2
                    height: parent.height
                    color: line.modelData.t === "add" ? Theme.success : Theme.danger
                    opacity: 0.8
                }
                Text {
                    id: sign
                    x: 10
                    y: 1
                    text: line.modelData.t === "add" ? "+" : line.modelData.t === "del" ? "−" : " "
                    color: line.modelData.t === "add" ? Theme.success : Theme.danger
                    font.family: Theme.fontMono
                    font.pixelSize: 12
                }
                Text {
                    id: txt
                    x: 26
                    y: 1
                    width: parent.width - 36
                    text: line.modelData.text === "" ? " " : line.modelData.text
                    color: line.modelData.t === "add" ? "#c8f2da" : line.modelData.t === "del" ? "#f6c9c9" : Theme.textMuted
                    font.family: Theme.fontMono
                    font.pixelSize: 12
                    wrapMode: Text.WrapAnywhere
                    textFormat: Text.PlainText
                }
            }
        }
        Item { width: 1; height: 6 }

        MouseArea {
            id: more
            visible: dv.rows.length > dv.maxLines
            width: parent.width
            height: visible ? 28 : 0
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: dv.expanded = !dv.expanded
            Rectangle { width: parent.width; height: 1; color: Theme.border }
            Text {
                anchors.centerIn: parent
                text: dv.expanded ? "Show less" : "Show " + (dv.rows.length - dv.maxLines) + " more lines"
                color: more.containsMouse ? Theme.text : Theme.textMuted
                font.pixelSize: 12
            }
        }
    }
}
