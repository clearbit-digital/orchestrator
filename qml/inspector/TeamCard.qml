import QtQuick
import QtQuick.Layouts
import Orchestrator

// Compact live card for a team member.
Rectangle {
    id: tc
    property var agent: null
    property bool current: false
    implicitHeight: col.implicitHeight + 20
    radius: Theme.r4
    color: current ? Theme.alpha(Theme.accent, 0.07) : ma.containsMouse ? Theme.surfaceHover : Theme.surface
    border.color: current ? Theme.alpha(Theme.accent, 0.45) : ma.containsMouse ? Theme.borderStrong : Theme.border
    Behavior on color { ColorAnimation { duration: Theme.durFast } }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: Store.openAgent(tc.agent)
    }

    ColumnLayout {
        id: col
        x: 10
        y: 10
        width: parent.width - 20
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            EngineMark {
                engine: tc.agent ? tc.agent.engine : "claude"
                role: tc.agent ? tc.agent.role : ""
                size: 22
            }
            Text {
                Layout.fillWidth: true
                text: tc.agent ? tc.agent.name : ""
                color: Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            CountBadge { count: tc.agent ? tc.agent.pendingPermissions : 0; tint: Theme.warning; iconName: "shield" }
            Row {
                spacing: 5
                StatusDot { status: tc.agent ? tc.agent.status : "stopped"; size: 7; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: tc.agent ? Theme.statusLabel(tc.agent.status) : ""
                    color: Theme.statusColor(tc.agent ? tc.agent.status : "")
                    font.pixelSize: 11
                    font.weight: Font.Medium
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
        Text {
            Layout.fillWidth: true
            visible: text !== ""
            text: tc.agent ? tc.agent.title : ""
            color: Theme.textSecondary
            font.pixelSize: 12
            font.weight: Font.Medium
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            visible: text !== ""
            text: tc.agent ? (tc.agent.busy && tc.agent.statusText ? tc.agent.statusText : tc.agent.summary) : ""
            color: Theme.textMuted
            font.pixelSize: 12
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
            lineHeight: 1.15
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            EngineBadge { engine: tc.agent ? tc.agent.engine : "claude"; implicitHeight: 16; pixelSize: 9 }
            Text {
                Layout.fillWidth: true
                text: tc.agent ? Fmt.shortModel(tc.agent.model) : ""
                color: Theme.textFaint
                font.pixelSize: 11
                elide: Text.ElideRight
            }
            Text {
                text: tc.agent ? Fmt.cost(tc.agent.costUsd) + " · " + Fmt.ago(tc.agent.lastActivity) : ""
                color: Theme.textFaint
                font.pixelSize: 11
            }
        }
    }
}
