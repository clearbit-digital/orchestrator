pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Goals: long-running objectives, each pursued by one agent over many turns. Cards grouped by
// status | the selected goal's live GoalPanel. "New goal" opens NewGoalDialog.
//   GoalsPage { onOpenAgentRequested: (id) => Store.openAgentId(id); onGoalStarted: (id, a) => Store.openAgent(a) }
Rectangle {
    id: page
    color: Theme.paneBg

    signal openAgentRequested(string agentId)
    signal goalStarted(string goalId, var agent)    // a goal agent was started (it is App.currentAgent)
    signal closeRequested()
    property bool showClose: false

    readonly property color tint: "#38bdf8"
    property string selectedId: ""
    property var all: App.goals.goals               // overridable for previews
    readonly property var groups: {
        const order = ["active", "paused", "done", "stopped"]
        const labels = { active: "Active", paused: "Paused", done: "Done", stopped: "Stopped" }
        return order.map(s => ({ status: s, label: labels[s], goals: all.filter(g => g.status === s) }))
                    .filter(g => g.goals.length > 0)
    }
    readonly property var selected: {
        for (const g of all) if (g.id === selectedId) return g
        return null
    }
    property var pendingDelete: null
    readonly property alias panel: panel

    function newGoal(cwd, objective) { newDialog.openFor(cwd || "", objective || "") }
    function select(id) { selectedId = id }

    onAllChanged: {
        for (const g of all) if (g.id === selectedId) return
        const firstActive = all.find(g => g.status === "active") || all.find(g => g.status === "paused")
        selectedId = firstActive ? firstActive.id : all.length > 0 ? all[0].id : ""
    }
    Component.onCompleted: if (!selected && groups.length > 0) selectedId = groups[0].goals[0].id

    NewGoalDialog {
        id: newDialog
        onGoalStarted: (id, agent) => { page.selectedId = id; page.goalStarted(id, agent) }
    }
    ConfirmActionDialog {
        id: deleteDialog
        title: "Delete goal?"
        message: "The goal and its todo list are removed. The agent and its conversation stay."
        detail: page.pendingDelete ? page.pendingDelete.objective : ""
        confirmText: "Delete goal"
        confirmIcon: "trash"
        onConfirmed: {
            close()
            if (page.pendingDelete) App.goals.deleteGoal(page.pendingDelete.id)
            page.pendingDelete = null
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- page header ---------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 67
            Layout.leftMargin: 20
            Layout.rightMargin: 14
            spacing: 12
            Rectangle {
                Layout.preferredWidth: 34
                Layout.preferredHeight: 34
                radius: Theme.rad(9)
                color: Theme.alpha(page.tint, 0.14)
                border.color: Theme.alpha(page.tint, 0.3)
                Icon { anchors.centerIn: parent; name: "target"; size: 17; color: page.tint }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: "Goals"
                    color: Theme.text
                    font.pixelSize: 16
                    font.weight: Font.DemiBold
                    font.letterSpacing: -0.15
                }
                Text {
                    Layout.fillWidth: true
                    text: "Long-running objectives: one agent plans its todos and keeps going, turn after turn, until it's done"
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            Btn {
                variant: "primary"
                iconName: "plus"
                text: "New goal"
                onClicked: page.newGoal()
            }
            IconBtn {
                visible: page.showClose
                iconName: "x"
                tip: "Close"
                onClicked: page.closeRequested()
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        RowLayout {
            visible: page.all.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // ---- cards ------------------------------------------------------------------------
            Flickable {
                id: cards
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentHeight: cardsCol.implicitHeight + 40
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                ColumnLayout {
                    id: cardsCol
                    x: 24
                    y: 16
                    width: Math.min(cards.width - 48, 1100)
                    spacing: 8
                    Repeater {
                        model: page.groups
                        delegate: ColumnLayout {
                            id: grp
                            required property var modelData
                            required property int index
                            Layout.fillWidth: true
                            Layout.topMargin: index > 0 ? 14 : 0
                            spacing: 8
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Rectangle {
                                    Layout.preferredWidth: 6
                                    Layout.preferredHeight: 6
                                    radius: Theme.rad(3)
                                    color: groupPill.tint
                                    GoalStatusPill { id: groupPill; visible: false; status: grp.modelData.status }
                                }
                                Text {
                                    text: grp.modelData.label.toUpperCase()
                                    color: Theme.textFaint
                                    font.pixelSize: 10
                                    font.weight: Font.DemiBold
                                    font.letterSpacing: 0.9
                                }
                                Text {
                                    text: grp.modelData.goals.length
                                    color: Theme.textDisabled
                                    font.pixelSize: 10
                                    font.weight: Font.DemiBold
                                }
                                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSoft }
                            }
                            Repeater {
                                model: grp.modelData.goals
                                delegate: GoalCard {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    goal: modelData
                                    active: page.selectedId === modelData.id
                                    onClicked: page.select(modelData.id)
                                    onOpenAgentRequested: (id) => page.openAgentRequested(id)
                                }
                            }
                        }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }

            // ---- detail -----------------------------------------------------------------------
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: 380
                color: Theme.bgSidebar
                Flickable {
                    id: detail
                    anchors.fill: parent
                    visible: page.selected !== null
                    clip: true
                    contentHeight: detailCol.implicitHeight + 36
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: AppScrollBar {}
                    ColumnLayout {
                        id: detailCol
                        x: 18
                        y: 16
                        width: detail.width - 36
                        spacing: 14
                        GoalPanel {
                            id: panel
                            Layout.fillWidth: true
                            goalId: page.selectedId
                            framed: false
                            showAgent: true
                            maxListHeight: 100000
                            onOpenAgentRequested: (id) => page.openAgentRequested(id)
                        }
                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 12
                            rowSpacing: 6
                            Text { text: "Project"; color: Theme.textFaint; font.pixelSize: 12 }
                            Text {
                                Layout.fillWidth: true
                                text: page.selected ? App.shortenPath(page.selected.projectPath) : ""
                                color: Theme.textSecondary
                                font.pixelSize: 12
                                font.family: Theme.fontMono
                                elide: Text.ElideMiddle
                            }
                            Text { text: "Started"; color: Theme.textFaint; font.pixelSize: 12 }
                            Text {
                                text: page.selected ? Fmt.dateTime(page.selected.createdAt) + "  ·  " + Fmt.ago(page.selected.createdAt) : ""
                                color: Theme.textSecondary
                                font.pixelSize: 12
                            }
                            Text { text: "Updated"; color: Theme.textFaint; font.pixelSize: 12 }
                            Text {
                                text: page.selected ? Fmt.ago(page.selected.updatedAt) : ""
                                color: Theme.textSecondary
                                font.pixelSize: 12
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Btn {
                                visible: page.selected !== null && page.selected.status !== "active" && page.selected.status !== "paused"
                                small: true
                                iconName: "rotate-ccw"
                                text: "New goal like this"
                                onClicked: page.newGoal(page.selected.projectPath, page.selected.objective)
                            }
                            Item { Layout.fillWidth: true }
                            Btn {
                                small: true
                                variant: "ghost"
                                iconName: "trash"
                                text: "Delete"
                                onClicked: { page.pendingDelete = page.selected; deleteDialog.open() }
                            }
                        }
                    }
                }
                Text {
                    visible: page.selected === null
                    anchors.centerIn: parent
                    text: "Select a goal"
                    color: Theme.textFaint
                    font.pixelSize: 12
                }
            }
        }

        GoalsIntro {
            visible: page.all.length === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            tint: page.tint
            onNewRequested: page.newGoal()
            onExampleRequested: (text) => page.newGoal("", text)
        }
    }
}
