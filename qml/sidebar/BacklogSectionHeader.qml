import QtQuick
import Orchestrator

// Sidebar header over a project's backlog agents — the ones still working; finished ones leave the
// sidebar and stay reachable from the Backlogs page. Click toggles the section (closed by default);
// while closed it sums up what they're doing.
Item {
    id: hd
    property var agents: []                // Agent objects listed under it
    property string projectPath: ""        // All projects mode: folds away with its project
    property int baseIndent: 0

    readonly property bool open: Store.backlogSectionOpen
    readonly property bool collapsedAway: projectPath !== "" && Store.isCollapsed("proj:" + projectPath)
    readonly property int working: agents.filter(a => a.busy && a.status !== "waiting").length
    readonly property int waiting: agents.filter(a => Store.needsYou(a)).length
    readonly property bool hovered: ma.containsMouse || openBtn.hovered

    width: parent ? parent.width : 240
    height: collapsedAway ? 0 : 30
    visible: height > 0.5
    opacity: collapsedAway ? 0 : 1
    clip: true
    Behavior on height { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
    Behavior on opacity { NumberAnimation { duration: Theme.dur } }

    MouseArea {
        id: ma
        anchors.fill: parent
        anchors.leftMargin: 8
        anchors.rightMargin: 8
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: Store.toggleCollapsed("nav:backlog-open")
        Rectangle {
            anchors.fill: parent
            radius: Theme.r2
            color: ma.containsMouse ? Theme.hover : "transparent"
        }
    }

    Icon {
        id: chev
        x: 8 + hd.baseIndent + 8
        anchors.verticalCenter: parent.verticalCenter
        name: "chevron-right"
        size: 12
        color: hd.hovered ? Theme.textSecondary : Theme.textFaint
        rotation: hd.open ? 90 : 0
        Behavior on rotation { NumberAnimation { duration: Theme.dur } }
    }
    Icon {
        id: ic
        anchors.left: chev.right
        anchors.leftMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        name: "list-todo"
        size: 13
        color: hd.hovered ? Theme.textMuted : Theme.textFaint
    }
    Text {
        id: label
        anchors.left: ic.right
        anchors.leftMargin: 7
        anchors.verticalCenter: parent.verticalCenter
        text: "BACKLOG AGENTS"
        color: hd.hovered ? Theme.textMuted : Theme.textFaint
        font.pixelSize: 10
        font.weight: Font.DemiBold
        font.letterSpacing: 0.9
    }
    Text {
        anchors.left: label.right
        anchors.leftMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        text: hd.agents.length
        color: Theme.textDisabled
        font.pixelSize: 10
        font.weight: Font.DemiBold
    }

    Row {
        anchors.right: parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6
        // summary while closed (hover swaps it for the button)
        Row {
            visible: !hd.open && !hd.hovered && hd.working > 0
            spacing: 5
            anchors.verticalCenter: parent.verticalCenter
            StatusDot { status: "busy"; size: 6; anchors.verticalCenter: parent.verticalCenter }
            Text {
                text: hd.working
                color: Theme.textMuted
                font.pixelSize: 11
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        CountBadge {
            count: hd.open || hd.hovered ? 0 : hd.waiting
            tint: Theme.warning
            iconName: "shield"
            anchors.verticalCenter: parent.verticalCenter
        }
        IconBtn {
            id: openBtn
            visible: hd.hovered
            boxSize: 22
            iconSize: 13
            iconName: "arrow-right"
            tip: "Open Backlogs — finished agents are there"
            onClicked: Store.openBacklogs()
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
