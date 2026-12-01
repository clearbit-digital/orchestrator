pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Goal list card: objective, status pill + reason, todo progress, turn counter, agent link.
//   GoalCard { goal: modelData; active: page.selectedId === modelData.id; onClicked: … }
MouseArea {
    id: card
    property var goal: ({})
    property bool active: false
    signal openAgentRequested(string agentId)

    readonly property string status: goal.status || "stopped"
    readonly property var agent: goal.agentId ? (App.agents.count, App.agentById(goal.agentId)) : null
    readonly property color tint: pill.tint

    implicitHeight: col.implicitHeight + 28
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor

    Rectangle {
        anchors.fill: parent
        radius: Theme.r4
        color: card.active ? Theme.surfaceHover : card.containsMouse ? Theme.surfaceHover : Theme.surface
        border.color: card.active ? Theme.alpha(Theme.accent, 0.55) : card.containsMouse ? Theme.borderStrong : Theme.border
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }
    // status stripe
    Rectangle {
        x: 0
        y: 14
        width: 3
        height: parent.height - 28
        radius: Theme.rad(1.5)
        color: card.tint
        opacity: card.status === "stopped" ? 0.4 : 0.9
    }

    ColumnLayout {
        id: col
        x: 16
        y: 14
        width: parent.width - 30
        spacing: 9

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                Layout.fillWidth: true
                text: card.goal.objective || ""
                color: card.status === "stopped" ? Theme.textMuted : Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
                maximumLineCount: 2
                elide: Text.ElideRight
                lineHeight: 1.15
            }
            GoalStatusPill {
                id: pill
                Layout.alignment: Qt.AlignTop
                status: card.status
            }
        }
        Text {
            visible: text !== ""
            Layout.fillWidth: true
            Layout.topMargin: -4
            text: card.status === "done" ? (card.goal.summary || "") : (card.goal.statusReason || "")
            color: card.status === "paused" ? Theme.warning : Theme.textFaint
            font.pixelSize: 11
            elide: Text.ElideRight
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 5
                radius: Theme.rad(2.5)
                color: Theme.surfaceActive
                Rectangle {
                    width: (card.goal.total || 0) > 0 ? Math.max(5, parent.width * card.goal.done / card.goal.total) : 0
                    height: parent.height
                    radius: Theme.rad(2.5)
                    color: card.status === "done" ? Theme.success : card.status === "active" ? Theme.busy : Theme.textMuted
                }
            }
            Text {
                text: (card.goal.done || 0) + "/" + (card.goal.total || 0)
                color: Theme.textMuted
                font.pixelSize: 11
                font.family: Theme.fontMono
            }
            Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 12; color: Theme.border }
            Row {
                spacing: 4
                Icon { name: "refresh"; size: 11; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: (card.goal.turns || 0) + "/" + (card.goal.maxTurns || 0)
                    color: (card.goal.turns || 0) >= (card.goal.maxTurns || 1) * 0.85 && card.status !== "done" ? Theme.warning : Theme.textMuted
                    font.pixelSize: 11
                    font.family: Theme.fontMono
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 4
            ChipButton {
                Layout.leftMargin: -7
                Layout.maximumWidth: 200
                iconName: "bot"
                tint: card.agent && card.agent.busy ? Theme.busy : Theme.textFaint
                text: card.agent ? card.agent.name : "agent gone"
                enabled: card.agent !== null
                tip: "Open agent"
                onClicked: card.openAgentRequested(card.goal.agentId)
            }
            ChipButton {
                Layout.maximumWidth: 160
                iconName: "folder"
                text: Ui.fileName(card.goal.projectPath || "") || "—"
                tip: App.shortenPath(card.goal.projectPath || "") + " — click to copy"
                onClicked: { App.copyToClipboard(card.goal.projectPath); Store.toast("Path copied", App.shortenPath(card.goal.projectPath), "", "success") }
            }
            Item { Layout.fillWidth: true }
            Text {
                text: Fmt.ago(card.goal.updatedAt)
                color: Theme.textFaint
                font.pixelSize: 11
            }
        }
    }
}
