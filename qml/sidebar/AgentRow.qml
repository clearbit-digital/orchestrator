import QtQuick
import QtQuick.Controls
import Orchestrator

// One agent in the sidebar project tree.
Item {
    id: row
    property var agent: null
    property int depth: 0
    property string projectPath: ""
    property int baseIndent: 18            // room for the project header chevron (All projects mode)
    property bool inBacklogSection: false  // under "Backlog agents": folds away with it (unless it's the open agent)
    signal contextMenuRequested(var agent)

    property bool removeArmed: false       // Alt+click: the row asks for a second Alt+click to remove
    property bool cancelGuard: false       // a click cancelled the removal: swallow the double-click that may follow

    readonly property string agentId: agent ? agent.id : ""
    readonly property string status: agent ? agent.status : "stopped"
    readonly property int childCount: agent ? (App.agents.count, App.agents.childrenOf(agent.id).length) : 0
    readonly property bool collapsedAway: {
        if (projectPath !== "" && Store.isCollapsed("proj:" + projectPath)) return true
        if (inBacklogSection && !Store.backlogSectionOpen && App.currentAgent !== agent) return true
        let p = agent ? agent.parentId : ""
        let guard = 0
        while (p && guard++ < 16) {
            if (Store.isCollapsed(p)) return true
            const a = App.agentById(p)
            p = a ? a.parentId : ""
        }
        return false
    }
    readonly property bool selected: agent !== null && App.currentAgent === agent && Store.view === "agent"
    readonly property bool picking: Store.agentSelectMode
    readonly property bool picked: agent !== null && Store.selectedAgentIds.indexOf(agent.id) >= 0
    readonly property bool renaming: agent !== null && Store.renamingId === agent.id && Store.renameIn === "sidebar"
    readonly property string subline: {
        if (!agent) return ""
        if (status === "waiting" || status === "error" || status === "queued")
            return agent.statusText || Theme.statusLabel(status)
        if (agent.title !== "" && agent.title !== agent.name) return agent.title
        if (status === "busy" || status === "starting")
            return agent.statusText || Theme.statusLabel(status)
        return agent.summary || agent.statusText || Theme.statusLabel(status)
    }
    readonly property int indent: depth * 18

    onAgentChanged: removeArmed = false
    onCollapsedAwayChanged: if (collapsedAway) removeArmed = false
    onPickingChanged: if (picking) removeArmed = false

    function confirmRemove() {
        const a = row.agent
        if (!a) return
        const name = a.name
        disarmRemove()
        App.removeAgent(a.id, true)
        Store.toast("Removed " + name, "", "", "info")
    }
    function disarmRemove() {
        removeArmed = false
        cancelGuard = true
        cancelGuardTimer.restart()
    }
    Timer {
        id: cancelGuardTimer
        interval: 400
        onTriggered: row.cancelGuard = false
    }

    width: parent ? parent.width : 240
    height: collapsedAway ? 0 : Theme.dense(48)
    visible: height > 0.5
    opacity: collapsedAway ? 0 : 1
    clip: true
    Behavior on height { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
    Behavior on opacity { NumberAnimation { duration: Theme.dur } }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: (m) => {
            if (row.picking) {
                if (m.button === Qt.LeftButton) Store.toggleAgentSelected(row.agentId)
            } else if (m.button === Qt.RightButton) {
                row.removeArmed = false
                row.contextMenuRequested(row.agent)
            } else if (row.removeArmed) {
                if (m.modifiers & Qt.AltModifier) row.confirmRemove()
                else row.disarmRemove()
            } else if ((m.modifiers & Qt.AltModifier) && row.agent) {
                row.removeArmed = true
            } else {
                Store.openAgent(row.agent)
            }
        }
        onDoubleClicked: (m) => {
            if (row.picking) return
            if (row.removeArmed) {
                if (m.modifiers & Qt.AltModifier) row.confirmRemove()
                return
            }
            if (!row.cancelGuard) Store.startRename(row.agentId, "sidebar")
        }
    }

    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        anchors.topMargin: 1
        anchors.bottomMargin: 1
        radius: Theme.r3
        color: row.picked ? Theme.alpha(Theme.danger, 0.08) : row.selected && !row.picking ? Theme.selected : ma.containsMouse ? Theme.hover : "transparent"
        border.color: row.picked ? Theme.alpha(Theme.danger, 0.35) : row.selected && !row.picking ? Theme.alpha("#ffffff", 0.05) : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }

    // tree guide
    Rectangle {
        visible: row.depth > 0
        x: 8 + row.baseIndent + (row.depth - 1) * 18 + 33
        y: 0
        width: 1
        height: row.height
        color: Theme.border
    }

    // collapse chevron
    MouseArea {
        id: chev
        visible: row.childCount > 0 && !row.picking && !row.removeArmed
        x: 8 + row.baseIndent + row.indent + 2
        anchors.verticalCenter: parent.verticalCenter
        width: 16; height: 24
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: Store.toggleCollapsed(row.agentId)
        Icon {
            anchors.centerIn: parent
            name: "chevron-right"
            size: 13
            color: chev.containsMouse ? Theme.text : Theme.textFaint
            rotation: Store.isCollapsed(row.agentId) ? 0 : 90
            Behavior on rotation { NumberAnimation { duration: Theme.dur } }
        }
    }

    AppCheck {
        visible: row.picking
        x: 8 + row.baseIndent + row.indent + 2
        anchors.verticalCenter: parent.verticalCenter
        tint: Theme.danger
        checked: row.picked
        onToggled: Store.toggleAgentSelected(row.agentId)
    }

    EngineMark {
        id: mark
        x: 8 + row.baseIndent + row.indent + 20
        anchors.verticalCenter: parent.verticalCenter
        engine: row.agent ? row.agent.engine : "claude"
        role: row.agent ? row.agent.role : ""
        size: 26
        Rectangle {
            width: 12; height: 12; radius: Theme.rad(6)
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.rightMargin: -3
            anchors.bottomMargin: -3
            color: Theme.bgSidebar
            visible: row.agent && row.agent.role !== "orchestrator"
            StatusDot { anchors.centerIn: parent; status: row.status; size: 7 }
        }
    }

    Column {
        anchors.left: mark.right
        anchors.leftMargin: 10
        anchors.right: badges.left
        anchors.rightMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2

        Row {
            width: parent.width
            spacing: 6
            Text {
                visible: !row.renaming
                width: Math.min(implicitWidth, parent.width - eb.width - (orchDot.visible ? orchDot.width + 6 : 0) - 6)
                text: row.agent ? row.agent.name : ""
                color: row.selected ? Theme.text : Theme.textSecondary
                font.pixelSize: 13
                font.weight: row.selected || (row.agent && row.agent.unreadCount > 0) ? Font.DemiBold : Font.Medium
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
            }
            Field {
                id: renameField
                visible: row.renaming
                width: parent.width
                height: 22
                leftPadding: 6
                font.pixelSize: 13
                onVisibleChanged: if (visible) { text = row.agent.name; forceActiveFocus(); selectAll() }
                onAccepted: { row.agent.name = text; Store.renamingId = "" }
                onActiveFocusChanged: if (!activeFocus && row.renaming) Store.renamingId = ""
                Keys.onEscapePressed: Store.renamingId = ""
            }
            StatusDot {
                id: orchDot
                visible: !row.renaming && row.agent && row.agent.role === "orchestrator"
                status: row.status
                size: 7
                anchors.verticalCenter: parent.verticalCenter
            }
            EngineBadge {
                id: eb
                visible: !row.renaming
                engine: row.agent ? row.agent.engine : "claude"
                implicitHeight: 15
                pixelSize: 9
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        Text {
            width: parent.width
            text: row.subline
            color: row.status === "waiting" ? Theme.alpha(Theme.warning, 0.9)
                 : row.status === "error" ? Theme.alpha(Theme.danger, 0.9)
                 : row.agent && row.agent.title !== "" && row.agent.title !== row.agent.name && row.subline === row.agent.title ? Theme.textMuted
                 : Theme.textFaint
            font.pixelSize: 12
            elide: Text.ElideRight
            maximumLineCount: 1
        }
    }

    Row {
        id: badges
        anchors.right: parent.right
        anchors.rightMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        spacing: 4
        Icon {
            // Claude Code moved it off the model you picked (the header's model chip says to which and why)
            visible: !!(row.agent && row.agent.modelFallbackFrom)
            name: "alert-triangle"
            size: 13
            color: Theme.warning
            anchors.verticalCenter: parent.verticalCenter
        }
        CountBadge {
            count: row.agent ? row.agent.pendingSpawns : 0
            tint: Theme.warning
            iconName: "users"
            anchors.verticalCenter: parent.verticalCenter
        }
        CountBadge {
            count: row.agent ? row.agent.pendingPermissions : 0
            tint: Theme.warning
            iconName: "shield"
            anchors.verticalCenter: parent.verticalCenter
        }
        CountBadge {
            count: row.agent ? row.agent.unreadCount : 0
            tint: Theme.accent
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    // Alt+click lands here: in place of the row, "are you sure" — a second Alt+click removes
    Rectangle {
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        anchors.topMargin: 1
        anchors.bottomMargin: 1
        radius: Theme.r3
        color: Theme.mix(Theme.bgSidebar, Theme.danger, 0.16)
        border.color: Theme.alpha(Theme.danger, 0.45)
        visible: opacity > 0.001
        opacity: row.removeArmed ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.durFast } }

        Icon {
            id: hintIcon
            anchors.left: parent.left
            anchors.leftMargin: 11
            anchors.verticalCenter: parent.verticalCenter
            name: "trash"
            size: 14
            color: Theme.danger
        }
        Text {
            anchors.left: hintIcon.right
            anchors.leftMargin: 8
            anchors.right: cancelBtn.left
            anchors.rightMargin: 6
            anchors.verticalCenter: parent.verticalCenter
            text: "Click again to remove"
            color: Theme.text
            font.pixelSize: 12
            elide: Text.ElideRight
        }
        Btn {
            id: cancelBtn
            anchors.right: parent.right
            anchors.rightMargin: 5
            anchors.verticalCenter: parent.verticalCenter
            small: true
            variant: "ghost"
            text: "Cancel"
            onClicked: row.disarmRemove()
        }
    }
}
