import QtQuick
import Orchestrator

TxRow {
    id: it
    required property string itemId
    required property string text
    required property var timestamp
    required property var meta
    // Rewind is offered once the message is in the saved session (entryId) and the agent is idle.
    readonly property bool canRewind: agent !== null && (meta.entryId || "") !== "" && !meta.queued
    turnActions: true
    padTop: 14
    padBottom: 8
    gutterIcon: "user"
    gutterTint: Theme.textSecondary
    gutterOffset: 8

    Rectangle {
        id: bubble
        width: parent.width
        height: body.implicitHeight + 22
        radius: Theme.r5
        color: Theme.surface
        border.color: Theme.border

        HoverHandler { id: hover }

        TextEdit {
            id: body
            x: 14
            y: 11
            width: parent.width - 28 - (time.visible ? time.width + 8 : 0) - (rewindBtn.visible ? rewindBtn.width + 4 : 0)
            text: it.text
            textFormat: TextEdit.PlainText
            readOnly: true
            selectByMouse: true
            wrapMode: TextEdit.Wrap
            color: Theme.text
            font.pixelSize: 13
            selectionColor: Theme.alpha(Theme.accent, 0.45)
            selectedTextColor: Theme.text
        }
        IconBtn {
            id: rewindBtn
            visible: it.canRewind && (hover.hovered || hovered)
            anchors.right: time.visible ? time.left : parent.right
            anchors.rightMargin: time.visible ? 4 : 8
            y: 6
            boxSize: 24
            iconSize: 14
            iconName: "rotate-ccw"
            tip: it.agent && it.agent.busy ? "Rewind (interrupt the agent first)" : "Rewind to before this message…"
            enabled: it.agent && !it.agent.busy
            onClicked: Store.rewindRequested(it.agent, it.itemId, it.text)
        }
        Text {
            id: time
            visible: text !== ""
            anchors.right: parent.right
            anchors.rightMargin: 12
            y: 13
            text: Fmt.time(it.timestamp)
            color: Theme.textFaint
            font.pixelSize: 11
        }
    }
}
