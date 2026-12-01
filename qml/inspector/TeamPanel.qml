import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Orchestrator team: live member cards + team comms + direct message box.
ColumnLayout {
    id: tp
    property var root: null       // the orchestrator
    property var current: null    // agent being viewed
    spacing: 0

    readonly property var workers: root ? (App.agents.count, App.agents.childrenOf(root.id)) : []
    readonly property var members: root ? [root].concat(workers) : []
    readonly property var memberIds: members.map(a => a.id).concat(["user"])

    // ---- members ------------------------------------------------------------
    SectionHeader {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 12
        Layout.topMargin: 14
        text: "Team"
        detail: tp.workers.length + (tp.workers.length === 1 ? " worker" : " workers")
    }

    Flickable {
        id: membersFlick
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(membersCol.implicitHeight, Math.max(150, (tp.parent ? tp.parent.height : 600) * 0.48))
        Layout.topMargin: 6
        contentHeight: membersCol.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}
        Column {
            id: membersCol
            x: 12
            width: membersFlick.width - 24
            spacing: 6
            Repeater {
                model: tp.members
                delegate: TeamCard {
                    required property var modelData
                    width: membersCol.width
                    agent: modelData
                    current: modelData === tp.current
                }
            }
            Text {
                visible: tp.workers.length === 0
                width: parent.width
                text: "No workers yet. The orchestrator spawns them as it splits up the task."
                color: Theme.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
                topPadding: 4
            }
        }
    }

    // ---- comms ----------------------------------------------------------------
    Rectangle { Layout.fillWidth: true; Layout.topMargin: 12; Layout.preferredHeight: 1; color: Theme.border }

    SectionHeader {
        Layout.fillWidth: true
        Layout.leftMargin: 16
        Layout.rightMargin: 12
        Layout.topMargin: 12
        text: "Comms"
        detail: feed.count > 0 ? String(feed.count) : ""
        CountBadge {
            count: feed.openQuestions
            tint: Theme.warning
            iconName: "help-circle"
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    CommsFeed {
        id: feed
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.leftMargin: 8
        Layout.rightMargin: 8
        Layout.topMargin: 6
        filterIds: tp.memberIds
        compact: true
    }

    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

    CommsComposer {
        Layout.fillWidth: true
        Layout.margins: 12
        targets: tp.members
        preferred: tp.current
    }
}
