import QtQuick
import QtQuick.Controls
import Orchestrator

// Per-agent actions (sidebar, cards, header "more" button).
AppMenu {
    id: m
    property var agent: null
    readonly property bool alive: agent ? agent.alive : false

    AppMenuItem {
        text: "Open"
        iconName: "arrow-right"
        onTriggered: Store.openAgent(m.agent)
    }
    AppMenuItem {
        text: "Rename"
        iconName: "pencil"
        shortcutText: "F2"
        onTriggered: {
            Store.openAgent(m.agent)
            Store.startRename(m.agent.id, "header")
        }
    }
    AppMenuSeparator {}
    AppMenuItem {
        text: "Interrupt turn"
        iconName: "circle-stop"
        enabled: m.agent ? m.agent.busy : false
        onTriggered: m.agent.interrupt()
    }
    AppMenuItem {
        text: m.alive ? "Stop session" : "Resume session"
        iconName: m.alive ? "power" : "rotate-ccw"
        onTriggered: m.alive ? m.agent.stop() : m.agent.resume()
    }
    AppMenuItem {
        text: "Compact context"
        iconName: "layers"
        enabled: m.agent !== null
        onTriggered: m.agent.compact()
    }
    AppMenuItem {
        text: "Regenerate title"
        iconName: "sparkles"
        enabled: m.agent !== null && App.aiTitles
        onTriggered: App.refreshTitle(m.agent.id)
    }
    AppMenuItem {
        text: "Open in terminal"
        iconName: "square-terminal"
        onTriggered: Store.openInTerminalRequested(m.agent)
    }
    AppMenuItem {
        readonly property bool inProduct: m.agent !== null && Object.keys(App.workspace.productFor(m.agent.cwd)).length > 0
        visible: inProduct
        height: visible ? implicitHeight : 0
        text: "Dispatch change to siblings…"
        iconName: "split"
        onTriggered: Store.dispatchRequested(m.agent)
    }
    AppMenuItem {
        text: App.power.armed && App.power.scopeAgentId === (m.agent ? m.agent.id : "") ? "Cancel power off when finished" : "Power off when this finishes"
        iconName: "power"
        enabled: m.agent !== null
        onTriggered: {
            if (App.power.armed && App.power.scopeAgentId === m.agent.id) {
                App.power.disarm()
                Store.toast("Power off cancelled", "", "", "info")
                return
            }
            const o = App.power.lastOptions()
            App.power.arm({ action: o.action, ignoreWaiting: o.ignoreWaiting, scopeAgentId: m.agent.id })
            Store.toast("Will " + (o.action === "poweroff" ? "power off" : o.action) + " when " + m.agent.name + " finishes",
                        "You'll get a " + App.power.countdownSeconds + " s countdown first. Change the action from the power button in the sidebar.", m.agent.id, "info")
        }
    }
    AppMenuItem {
        text: "Ask for screenshots…"
        iconName: "camera"
        onTriggered: Store.screenshotsRequested(m.agent)
    }
    AppMenuItem {
        text: "Copy session ID"
        iconName: "copy"
        enabled: m.agent ? m.agent.sessionId !== "" : false
        onTriggered: {
            App.copyToClipboard(m.agent.sessionId)
            Store.toast("Session ID copied", m.agent.sessionId, "", "success")
        }
    }
    AppMenuItem {
        text: "Copy conversation"
        iconName: "copy"
        hint: "The whole conversation as markdown"
        enabled: m.agent !== null && m.agent.transcript.count > 0
        onTriggered: Store.copyConversation(m.agent)
    }
    AppMenuItem {
        text: "Export as Markdown…"
        iconName: "save"
        hint: "Save the conversation to a .md file"
        enabled: m.agent !== null && m.agent.transcript.count > 0
        onTriggered: Store.exportConversation(m.agent)
    }
    AppMenuItem {
        text: "Copy working directory"
        iconName: "folder"
        onTriggered: {
            App.copyToClipboard(m.agent.cwd)
            Store.toast("Path copied", App.shortenPath(m.agent.cwd), "", "success")
        }
    }
    AppMenuSeparator {}
    AppMenuItem {
        text: "Remove agent…"
        iconName: "trash"
        danger: true
        onTriggered: Store.removeRequested(m.agent)
    }
}
