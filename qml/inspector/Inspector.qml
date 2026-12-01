import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Right panel: goal progress (goal agents), orchestrator team (members + comms),
// files the agent changed and session details.
Rectangle {
    id: insp
    property var agent: null
    color: Theme.panelBg

    readonly property var teamRoot: {
        App.agents.count
        if (!agent) return null
        if (agent.role === "orchestrator") return agent
        if (agent.parentId) return App.agentById(agent.parentId)
        return null
    }
    readonly property bool hasTeam: teamRoot !== null
    readonly property string goalId: agent ? (App.goals.goals.length, App.goals.goalForAgent(agent.id)) : ""
    readonly property bool hasGoal: goalId !== ""
    readonly property var tabs: {
        const t = []
        if (hasGoal) t.push({ value: "goal", label: "Goal", icon: "target" })
        if (hasTeam) t.push({ value: "team", label: "Team", icon: "users" })
        t.push({ value: "files", label: "Files", icon: "file-pen" })
        t.push({ value: "details", label: "Details", icon: "info" })
        return t
    }
    property string tab: ""
    readonly property string effectiveTab: tabs.some(t => t.value === tab) ? tab : tabs[0].value

    onAgentChanged: tab = ""
    Connections {
        target: Store
        function onInspectorTabRequested(t) { insp.tab = t }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 67
            Layout.leftMargin: 12
            Layout.rightMargin: 8
            spacing: 8
            Segmented {
                Layout.fillWidth: true
                options: insp.tabs
                value: insp.effectiveTab
                onActivated: (v) => insp.tab = v
            }
            IconBtn {
                iconName: "x"
                tip: "Hide inspector"
                shortcut: "Ctrl+I"
                onClicked: Store.inspectorVisible = false
            }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: insp.effectiveTab === "goal" ? 0 : insp.effectiveTab === "team" ? 1 : insp.effectiveTab === "files" ? 2 : 3

            Flickable {
                id: goalFlick
                clip: true
                contentHeight: goalPanel.implicitHeight + 24
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                GoalPanel {
                    id: goalPanel
                    x: 12
                    y: 12
                    width: goalFlick.width - 24
                    goalId: insp.goalId
                    framed: false
                    showAgent: false
                    maxListHeight: Math.max(240, goalFlick.height - 220)
                    onOpenAgentRequested: (id) => Store.openAgentId(id)
                }
            }
            TeamPanel {
                root: insp.teamRoot
                current: insp.agent
            }
            ChangedFilesPanel {
                agent: insp.agent
            }
            DetailsPanel {
                agent: insp.agent
            }
        }
    }
}
