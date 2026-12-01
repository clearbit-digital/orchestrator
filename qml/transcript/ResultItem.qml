import QtQuick
import Orchestrator

// End-of-turn divider with duration / cost / tokens.
TxRow {
    id: it
    required property var meta
    gutter: false
    padTop: 10
    padBottom: 14
    readonly property var parts: {
        const m = it.meta || {}
        const p = []
        if (m.durationMs !== undefined) p.push(Fmt.duration(m.durationMs))
        if (m.costUsd !== undefined) p.push(Fmt.cost(m.costUsd))
        if (m.inputTokens !== undefined) p.push(Fmt.tokens(m.inputTokens) + " in")
        if (m.outputTokens !== undefined) p.push(Fmt.tokens(m.outputTokens) + " out")
        return p
    }

    Item {
        width: parent.width
        height: 22
        Rectangle {
            anchors.left: parent.left
            anchors.right: chip.left
            anchors.rightMargin: 10
            anchors.verticalCenter: parent.verticalCenter
            height: 1
            color: Theme.border
        }
        Rectangle {
            id: chip
            anchors.centerIn: parent
            width: row.implicitWidth + 20
            height: 22
            radius: Theme.rad(11)
            color: Theme.surface
            border.color: Theme.border
            Row {
                id: row
                anchors.centerIn: parent
                spacing: 6
                Icon { name: "check"; size: 12; color: Theme.success; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: "Turn complete"
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    anchors.verticalCenter: parent.verticalCenter
                }
                Repeater {
                    model: it.parts
                    delegate: Row {
                        required property string modelData
                        spacing: 6
                        anchors.verticalCenter: parent.verticalCenter
                        Rectangle { width: 3; height: 3; radius: Theme.rad(1.5); color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: modelData; color: Theme.textMuted; font.pixelSize: 12; font.family: Theme.fontMono }
                    }
                }
            }
        }
        Rectangle {
            anchors.left: chip.right
            anchors.leftMargin: 10
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 1
            color: Theme.border
        }
    }
}
