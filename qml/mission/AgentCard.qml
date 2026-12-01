import QtQuick
import QtQuick.Layouts
import Orchestrator

// Mission Control card for one agent.
Rectangle {
    id: card
    property var agent: null
    signal contextMenuRequested(var agent)

    readonly property var workers: agent && agent.role === "orchestrator" ? (App.agents.count, App.agents.childrenOf(agent.id)) : []
    readonly property var parentAgent: agent && agent.parentId ? (App.agents.count, App.agentById(agent.parentId)) : null
    readonly property string roleLine: {
        if (!agent) return ""
        if (agent.role === "orchestrator") return "Orchestrator · " + Fmt.plural(workers.length, "worker")
        if (agent.role === "worker") return "Worker" + (parentAgent ? " of " + parentAgent.name : "")
        return Theme.roleLabel(agent.role)
    }
    readonly property bool hot: agent && (agent.status === "waiting" || agent.pendingPermissions > 0)

    implicitHeight: 200
    radius: Theme.r5
    color: ma.containsMouse ? Theme.surfaceHover : Theme.surface
    border.color: hot ? Theme.alpha(Theme.warning, 0.45) : ma.containsMouse ? Theme.borderStrong : Theme.border
    Behavior on color { ColorAnimation { duration: Theme.durFast } }
    Behavior on border.color { ColorAnimation { duration: Theme.durFast } }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: (m) => m.button === Qt.RightButton ? card.contextMenuRequested(card.agent) : Store.openAgent(card.agent)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            EngineMark {
                engine: card.agent ? card.agent.engine : "claude"
                role: card.agent ? card.agent.role : ""
                size: 32
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Item {
                    Layout.fillWidth: true
                    implicitHeight: 20
                    Text {
                        id: cardName
                        anchors.verticalCenter: parent.verticalCenter
                        width: Math.min(implicitWidth, parent.width - cardBadge.width - 6)
                        text: card.agent ? card.agent.name : ""
                        color: Theme.text
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    EngineBadge {
                        id: cardBadge
                        anchors.left: cardName.right
                        anchors.leftMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        engine: card.agent ? card.agent.engine : "claude"
                        implicitHeight: 16
                        pixelSize: 9
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: card.roleLine
                    color: Theme.textFaint
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            CountBadge { count: card.agent ? card.agent.unreadCount : 0; tint: Theme.accent }
            Rectangle {
                implicitHeight: 22
                implicitWidth: sRow.implicitWidth + 16
                radius: Theme.rad(11)
                color: Theme.alpha(Theme.statusColor(card.agent ? card.agent.status : ""), 0.1)
                Row {
                    id: sRow
                    anchors.centerIn: parent
                    spacing: 6
                    StatusDot { status: card.agent ? card.agent.status : "stopped"; size: 7; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        text: card.agent ? Theme.statusLabel(card.agent.status) : ""
                        color: Theme.statusColor(card.agent ? card.agent.status : "")
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: card.agent && card.agent.busy && card.agent.statusText !== ""
            spacing: 6
            Spinner {
                visible: card.agent && card.agent.status !== "waiting"
                size: 13
            }
            Icon {
                visible: card.agent && card.agent.status === "waiting"
                name: "shield-alert"
                size: 13
                color: Theme.warning
            }
            Text {
                Layout.fillWidth: true
                text: card.agent ? card.agent.statusText : ""
                color: card.agent && card.agent.status === "waiting" ? Theme.warning : Theme.busy
                font.pixelSize: 12
                font.weight: Font.Medium
                elide: Text.ElideRight
            }
        }

        Text {
            Layout.fillWidth: true
            visible: card.agent && card.agent.title !== ""
            text: card.agent ? card.agent.title : ""
            color: Theme.text
            font.pixelSize: 13
            font.weight: Font.Medium
            elide: Text.ElideRight
        }

        Text {
            Layout.fillWidth: true
            Layout.fillHeight: true
            text: card.agent && card.agent.summary !== "" ? card.agent.summary : (card.agent && card.agent.task ? card.agent.task : "No summary yet.")
            color: card.agent && card.agent.summary !== "" ? Theme.textSecondary : Theme.textFaint
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.25
            maximumLineCount: Math.max(1, (card.agent && card.agent.busy && card.agent.statusText !== "" ? 2 : 3) - (card.agent && card.agent.title !== "" ? 1 : 0))
            elide: Text.ElideRight
            verticalAlignment: Text.AlignTop
        }

        Btn {
            visible: card.agent && card.agent.pendingPermissions > 0
            Layout.fillWidth: true
            small: true
            variant: "tinted"
            tint: Theme.warning
            iconName: "shield-alert"
            readonly property string firstTool: card.agent && (card.agent.pendingPermissionList || []).length > 0
                                                ? card.agent.pendingPermissionList[0].toolName : ""
            text: !card.agent ? ""
                  : card.agent.pendingPermissions === 1 && firstTool === "ExitPlanMode" ? "Review plan"
                  : card.agent.pendingPermissions === 1 && firstTool === "AskUserQuestion" ? "Answer question"
                  : "Review " + Fmt.plural(card.agent.pendingPermissions, "permission request")
            onClicked: Store.openAgent(card.agent)
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Icon { name: "folder"; size: 12; color: Theme.textFaint }
            Text {
                Layout.fillWidth: true
                text: card.agent ? App.shortenPath(card.agent.cwd) : ""
                color: Theme.textFaint
                font.pixelSize: 11
                font.family: Theme.fontMono
                elide: Text.ElideMiddle
            }
            Text {
                text: card.agent ? Fmt.cost(card.agent.costUsd) : ""
                color: Theme.textMuted
                font.pixelSize: 11
                font.family: Theme.fontMono
            }
            Rectangle { implicitWidth: 3; implicitHeight: 3; radius: Theme.rad(1.5); color: Theme.textFaint }
            Text {
                text: card.agent ? Fmt.ago(card.agent.lastActivity) : ""
                color: Theme.textFaint
                font.pixelSize: 11
            }
        }
    }
}
