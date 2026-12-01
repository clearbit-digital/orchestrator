import QtQuick
import Orchestrator

// Side-channel message between agents: distinct bubble with from → to header.
TxRow {
    id: it
    required property string itemId
    required property string text
    required property string fromName
    required property string toName
    required property string direction
    required property var meta
    required property var timestamp

    readonly property string msgKind: meta && meta.msgKind ? meta.msgKind : "message"
    readonly property color tint: Theme.msgKindColor(msgKind)
    readonly property bool outgoing: direction === "out"

    padTop: 6
    padBottom: 6
    gutterIcon: "radio"
    gutterTint: tint
    gutterOffset: 4
    copyText: text
    turnActions: true

    Item {
        width: parent.width
        height: bubble.height

        Rectangle {
            id: bubble
            readonly property real natural: Math.max(header.implicitWidth, bodyMeasure.implicitWidth) + 30
            width: Math.min(parent.width * 0.9, Math.max(280, natural))
            height: bcol.implicitHeight + 22
            x: it.outgoing ? parent.width - width : 0
            radius: Theme.r5
            color: Theme.alpha(it.tint, 0.06)
            border.color: Theme.alpha(it.tint, 0.26)

            Rectangle {
                width: 3
                radius: Theme.rad(1.5)
                height: parent.height - 20
                anchors.verticalCenter: parent.verticalCenter
                x: it.outgoing ? parent.width - 7 : 4
                color: it.tint
                opacity: 0.75
            }

            Column {
                id: bcol
                x: 15
                y: 11
                width: parent.width - 30
                spacing: 6

                Row {
                    id: header
                    spacing: 6
                    Icon { name: Icons.msgKind(it.msgKind); size: 13; color: it.tint; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        text: it.msgKind === "message" ? "Side channel" : Theme.msgKindLabel(it.msgKind)
                        color: it.tint
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Rectangle { width: 3; height: 3; radius: Theme.rad(1.5); color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        width: Math.min(implicitWidth, it.innerWidth * 0.3)
                        text: it.fromName
                        color: Theme.text
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Icon { name: "arrow-right"; size: 12; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        width: Math.min(implicitWidth, it.innerWidth * 0.3)
                        text: it.toName
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        elide: Text.ElideRight
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        text: Fmt.time(it.timestamp)
                        visible: text !== ""
                        color: Theme.textFaint
                        font.pixelSize: 11
                        leftPadding: 4
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Text {
                    id: bodyMeasure
                    visible: false
                    text: Ui.inlineHtml(it.text)
                    textFormat: Text.RichText
                    font.pixelSize: 13
                }
                TextEdit {
                    width: parent.width
                    textFormat: TextEdit.RichText
                    text: (Ui.colors, Ui.inlineHtml(it.text))
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.Wrap
                    color: Theme.text
                    font.pixelSize: 13
                    selectionColor: Theme.alpha(Theme.accent, 0.45)
                }
            }
        }
    }
}
