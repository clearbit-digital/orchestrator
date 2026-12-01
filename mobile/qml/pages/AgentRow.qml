import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Agent in a list: avatar + status, name, what it's doing, needs-you / unread badges.
// Workers are indented under their orchestrator with a tree line.
Item {
    id: r
    property var agent
    property int depth: 0
    property bool last: false
    property bool context: false       // shown only because a worker matched the filter
    property bool selected: false
    property bool compactRow: false
    readonly property string status: (Store.rev, agent.status)
    readonly property int pending: (Store.rev, agent.pendingPermissions)
    readonly property int unread: (Store.rev, agent.unreadCount)
    readonly property real indent: depth * 26

    implicitHeight: compactRow ? 64 : 80
    opacity: context ? 0.55 : 1
    Accessible.role: Accessible.Button
    Accessible.name: agent.name + ", " + Theme.statusLabel(status)

    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        radius: 16
        color: r.selected ? Theme.alpha(Theme.accent, 0.14) : "transparent"
    }
    Pressable {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        radius: 16
        onClicked: Nav.openAgent(r.agent.id)
        onPressAndHold: Nav.openSheet("menu", { agentId: r.agent.id })
    }

    // tree line for workers
    Rectangle {
        visible: r.depth > 0
        x: Theme.s4 + 21
        width: 1.5
        height: r.last ? parent.height / 2 : parent.height
        color: Theme.borderStrong
    }
    Rectangle {
        visible: r.depth > 0
        x: Theme.s4 + 21
        y: parent.height / 2
        width: 14
        height: 1.5
        color: Theme.borderStrong
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s4 + r.indent + (r.depth > 0 ? 12 : 0)
        anchors.rightMargin: Theme.s4
        spacing: Theme.s3

        Avatar { agent: r.agent; status: r.status; size: r.depth > 0 ? 36 : 44 }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            NameLine {
                Layout.fillWidth: true
                text: r.agent.name
                weight: r.unread > 0 ? Font.Bold : Font.DemiBold
                trailing: (Store.rev, Fmt.ago(r.agent.lastActivity))
                Badge { text: Theme.engineShort(r.agent.engine); tint: Theme.engineColor(r.agent.engine) }
                Badge {
                    visible: r.agent.role === "orchestrator" || r.agent.role === "goal"
                    text: r.agent.role === "goal" ? "Goal" : "Orch"
                    tint: r.agent.role === "goal" ? Theme.warning : Theme.orch
                }
            }
            Text {
                Layout.fillWidth: true
                visible: !r.compactRow
                text: r.agent.title || r.agent.task
                color: Theme.textSecondary
                font.pixelSize: Theme.fsLabel
                elide: Text.ElideRight
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: (Store.rev, r.agent.statusText)
                    color: r.status === "waiting" ? Theme.warning : r.status === "error" ? Theme.danger
                         : r.status === "busy" ? Theme.mix(Theme.busy, Theme.textMuted, 0.35) : Theme.textFaint
                    font.pixelSize: Theme.fsSmall
                    elide: Text.ElideRight
                }
                Rectangle {
                    visible: r.pending > 0
                    implicitWidth: pRow.implicitWidth + 12
                    implicitHeight: 20
                    radius: 10
                    color: Theme.alpha(Theme.warning, 0.18)
                    Row {
                        id: pRow
                        anchors.centerIn: parent
                        spacing: 3
                        Icon { name: "shield-alert"; size: 12; color: Theme.warning; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: r.pending; color: Theme.warning; font.pixelSize: 11; font.weight: Font.Bold; anchors.verticalCenter: parent.verticalCenter }
                    }
                }
                CountBadge { visible: r.unread > 0; count: r.unread; color: Theme.accent; textColor: Theme.accentText }
            }
        }
    }
}
