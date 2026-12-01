import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Actions for one agent (long-press in a list, or ⋯ in its chat).
Sheet {
    id: s
    property var data: ({})
    readonly property var agent: Store.agent(data.agentId || "")
    readonly property string status: (Store.rev, agent ? agent.status : "")
    title: agent ? agent.name : ""
    subtitle: agent ? agent.title : ""

    function run(fn) { s.close(); fn() }

    SheetOption { icon: "messages"; text: "Open chat"; visible: !s.data.fromChat; onClicked: s.run(() => Nav.openAgent(s.agent.id)) }
    SheetOption { icon: "info"; text: "Details"; hint: "Model, usage, context, session"; onClicked: s.run(() => Nav.openSheet("details", { agentId: s.agent.id })) }
    SheetOption { icon: "users"; text: "Team"; visible: s.agent && (s.agent.role === "orchestrator" || s.agent.role === "goal"); onClicked: s.run(() => Nav.openSheet("team", { agentId: s.agent.id })) }
    SheetOption { icon: "pencil"; text: "Rename"; onClicked: s.run(() => Nav.snack("Renaming isn't wired up yet")) }
    SheetOption { icon: "message-circle-question"; text: "Side question (btw)"; hint: "Ask without interrupting it"; onClicked: s.run(() => Nav.snack("Side questions aren't wired up yet")) }
    SheetOption { icon: "rotate-ccw"; text: "Rewind"; hint: "Back to one of your messages"; onClicked: s.run(() => Nav.snack("Rewind isn't wired up yet")) }
    SheetOption { icon: "git-fork"; text: "Fork"; hint: "Continue a copy in a new session"; onClicked: s.run(() => Nav.snack("Fork isn't wired up yet")) }
    SheetOption {
        visible: s.status === "busy"
        icon: "circle-stop"; text: "Interrupt"
        onClicked: s.run(() => { Store.interrupt(s.agent.id); Nav.snack("Interrupted " + s.agent.name) })
    }
    SheetOption {
        visible: s.status !== "stopped"
        icon: "square"; text: "Stop"; hint: "Ends the process; resume any time"
        onClicked: s.run(() => { Store.stopAgent(s.agent.id); Nav.snack("Stopped " + s.agent.name) })
    }
    SheetOption {
        visible: s.status === "stopped"
        icon: "play"; iconColor: Theme.success; text: "Resume"
        onClicked: s.run(() => { Store.resumeAgent(s.agent.id); Nav.snack("Resuming " + s.agent.name) })
    }
    SheetOption { icon: "trash"; text: "Remove"; destructive: true; onClicked: s.run(() => Nav.snack("Removing isn't wired up yet")) }
}
