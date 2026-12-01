import QtQuick
import QtQuick.Layouts
import Orchestrator

// "Ask Orchestrator": always-visible entry to the help agent. Once the helper is
// running this row *is* the helper (live status, unread, selection) — it never
// appears in the project tree.
MouseArea {
    id: he
    readonly property var agent: Store.helper
    readonly property bool active: agent !== null && App.currentAgent === agent && Store.view === "agent"
    readonly property string subline: {
        if (!agent) return "Help, setup and how-tos"
        if (agent.status === "waiting" || agent.status === "error") return agent.statusText || Theme.statusLabel(agent.status)
        if (agent.busy) return agent.statusText || "Thinking…"
        return agent.title !== "" ? agent.title : "Ready when you are"
    }
    implicitHeight: 44
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor
    onClicked: Store.openHelper()

    Rectangle {
        anchors.fill: parent
        radius: Theme.r3
        color: he.active ? Theme.alpha(Theme.accent, 0.12) : he.containsMouse ? Theme.hover : "transparent"
        border.color: he.active ? Theme.alpha(Theme.accent, 0.35) : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        spacing: 10

        Rectangle {
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            radius: Theme.rad(8)
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0; color: Theme.accent }
                GradientStop { position: 1; color: Theme.orchB }
            }
            Icon { anchors.centerIn: parent; name: "sparkles"; size: 15; color: "#ffffff" }
            Rectangle {
                visible: he.agent !== null
                width: 11; height: 11; radius: Theme.rad(5.5)
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: -3
                color: Theme.bgSidebar
                StatusDot { anchors.centerIn: parent; status: he.agent ? he.agent.status : "stopped"; size: 7 }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 1
            Text {
                Layout.fillWidth: true
                text: "Ask Orchestrator"
                color: he.active ? Theme.text : Theme.textSecondary
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                text: he.subline
                color: he.agent && he.agent.status === "waiting" ? Theme.warning : Theme.textFaint
                font.pixelSize: 11
                elide: Text.ElideRight
            }
        }
        CountBadge {
            count: he.agent ? he.agent.unreadCount + he.agent.pendingPermissions : 0
            tint: he.agent && he.agent.pendingPermissions > 0 ? Theme.warning : Theme.accent
        }
        Kbd { visible: he.containsMouse || !he.agent; keys: "F1" }
    }
}
