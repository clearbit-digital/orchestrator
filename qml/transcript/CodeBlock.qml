import QtQuick
import Orchestrator

// Highlighted code with language label, copy button and line clamp.
Rectangle {
    id: cb
    property string code
    property string lang
    property string title: ""
    property bool showHeader: true
    property int maxLines: 18
    property bool expanded: false
    property bool plain: false
    property color textColor: Theme.codeText
    readonly property int lines: Ui.lineCount(code)
    readonly property bool clamped: !expanded && lines > maxLines
    readonly property string shown: clamped ? Ui.firstLines(code, maxLines) : code

    implicitHeight: col.implicitHeight
    height: implicitHeight
    radius: Theme.r3
    color: Theme.bgInset
    border.color: Theme.border

    Column {
        id: col
        width: parent.width

        Item {
            visible: cb.showHeader
            width: parent.width
            height: visible ? 30 : 0
            Text {
                anchors.left: parent.left
                anchors.leftMargin: 12
                anchors.right: tools.left
                anchors.rightMargin: 8
                anchors.verticalCenter: parent.verticalCenter
                text: cb.title !== "" ? cb.title : (cb.lang !== "" ? cb.lang : "text")
                color: Theme.textMuted
                font.pixelSize: 11
                font.family: Theme.fontMono
                elide: Text.ElideMiddle
            }
            Row {
                id: tools
                anchors.right: parent.right
                anchors.rightMargin: 4
                anchors.verticalCenter: parent.verticalCenter
                spacing: 2
                Text {
                    text: Fmt.plural(cb.lines, "line")
                    color: Theme.textFaint
                    font.pixelSize: 11
                    anchors.verticalCenter: parent.verticalCenter
                    rightPadding: 4
                }
                IconBtn {
                    id: copyBtn
                    property bool copied: false
                    boxSize: 24
                    iconSize: 13
                    iconName: copied ? "check" : "copy"
                    iconColor: copied ? Theme.success : hovered ? Theme.text : Theme.textMuted
                    tip: copied ? "Copied" : "Copy"
                    onClicked: {
                        App.copyToClipboard(cb.code)
                        copied = true
                        copyTimer.restart()
                    }
                    Timer { id: copyTimer; interval: 1400; onTriggered: copyBtn.copied = false }
                }
            }
            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Theme.border
            }
        }

        Item {
            width: parent.width
            height: body.implicitHeight + 20
            TextEdit {
                id: body
                x: 12
                y: 10
                width: parent.width - 24
                textFormat: cb.plain ? TextEdit.PlainText : TextEdit.RichText
                text: cb.plain ? cb.shown : (Ui.colors, Ui.highlight(cb.shown, cb.lang))
                color: cb.textColor
                font.family: Theme.fontMono
                font.pixelSize: 12
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                selectionColor: Theme.alpha(Theme.accent, 0.45)
                selectedTextColor: Theme.text
            }
        }

        MouseArea {
            id: more
            visible: cb.lines > cb.maxLines
            width: parent.width
            height: visible ? 28 : 0
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: cb.expanded = !cb.expanded
            Rectangle {
                anchors.top: parent.top
                width: parent.width
                height: 1
                color: Theme.border
            }
            Row {
                anchors.centerIn: parent
                spacing: 6
                Icon {
                    name: cb.expanded ? "chevron-up" : "chevron-down"
                    size: 13
                    color: more.containsMouse ? Theme.text : Theme.textMuted
                    anchors.verticalCenter: parent.verticalCenter
                }
                Text {
                    text: cb.expanded ? "Show less" : "Show " + (cb.lines - cb.maxLines) + " more lines"
                    color: more.containsMouse ? Theme.text : Theme.textMuted
                    font.pixelSize: 12
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }
}
