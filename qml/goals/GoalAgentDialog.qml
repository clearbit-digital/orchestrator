pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// "Change agent" for a running goal: the engine + model that do the current and upcoming todos.
// Any engine / model is allowed, whatever the goal was started with. Parallel goals switch their workers
// (engine too); a single-agent goal keeps its engine (a session can't change it) and switches model.
//   GoalAgentDialog { id: gad; goalId: gp.goalId }   …   gad.openFor(goal)
ModalDialog {
    id: dlg
    property string goalId: ""
    property bool parallel: false
    property string leadEngine: "claude"
    property string engine: ""        // parallel: "" = same as the lead
    property string model: ""
    property string effort: ""
    readonly property string effEngine: parallel && engine !== "" ? engine : leadEngine

    function openFor(goal) {
        goalId = goal.id
        parallel = goal.parallel === true
        const lead = goal.agentId ? App.agentById(goal.agentId) : null
        leadEngine = lead ? lead.engine : "claude"
        if (parallel) {
            engine = goal.workerEngine || ""
            model = goal.workerModel || ""
            effort = goal.workerEffort || ""
        } else {
            engine = leadEngine
            model = lead ? lead.model : ""
            effort = lead ? lead.effort : ""
        }
        open()
    }
    function apply() {
        App.goals.setAgent(goalId, parallel ? engine : "", model.trim(), effort)
        close()
    }

    title: "Change agent"
    subtitle: parallel ? "Workers for the current and upcoming todos. Workers already running keep going (same-engine ones switch model)."
                       : "The agent working this goal switches model from its next turn."
    iconName: "bot"
    iconTint: "#38bdf8"
    width: 520

    FormRow {
        visible: dlg.parallel
        label: "Engine"
        hint: "any — not limited to what the goal started with"
        Segmented {
            Layout.fillWidth: true
            options: [
                { value: "", label: "Same as lead" },
                { value: "claude", label: "Claude Code", tint: Theme.cc, enabled: App.claudeAvailable },
                { value: "cmd", label: "Command Code", tint: Theme.cmd, enabled: App.cmdAvailable },
                { value: "cursor", label: "Cursor", enabled: App.cursorAvailable },
                { value: "codex", label: "Codex", tint: Theme.codex, enabled: App.codexAvailable },
                { value: "opencode", label: "OpenCode", tint: Theme.opencode, enabled: App.opencodeAvailable }
            ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", tint: Theme.ollama }] : [])
            value: dlg.engine
            onActivated: (v) => { if (v !== dlg.engine) { dlg.engine = v; dlg.model = ""; dlg.effort = "" } }
        }
    }
    FormRow {
        label: "Model"
        hint: !dlg.parallel ? Theme.engineName(dlg.leadEngine) : dlg.engine === "" ? "empty = the lead's model" : ""
        ModelChoice {
            Layout.fillWidth: true
            engine: dlg.effEngine
            model: dlg.model
            onEdited: (m) => dlg.model = m
        }
    }

    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn { variant: "primary"; iconName: "check"; text: "Switch agent"; onClicked: dlg.apply() }
    ]
}
