import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// An orchestrator's (or goal lead's) workers.
Sheet {
    id: s
    property var data: ({})
    readonly property var lead: Store.agent(data.agentId || "")
    readonly property var workers: Store.children(data.agentId || "")
    title: "Team"
    subtitle: lead ? lead.name + " · " + Fmt.plural(workers.length, "worker") : ""

    Repeater {
        model: s.workers
        AgentRow {
            required property var modelData
            Layout.fillWidth: true
            agent: modelData
        }
    }
    Text {
        Layout.fillWidth: true
        Layout.margins: Theme.s6
        visible: s.workers.length === 0
        text: "No workers yet."
        color: Theme.textMuted
        font.pixelSize: Theme.fsLabel
    }
}
