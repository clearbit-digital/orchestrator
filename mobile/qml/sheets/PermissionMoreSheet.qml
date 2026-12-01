import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

Sheet {
    id: s
    property var data: ({})
    title: "More options"

    function run(action) { s.close(); if (s.data.act) s.data.act(action) }

    SheetOption { icon: "check-circle"; iconColor: Theme.success; text: "Allow for this session"; hint: "Don't ask again for " + (s.data.toolName || "this tool") + " in this chat"; onClicked: s.run("always") }
    SheetOption {
        icon: "shield"; iconColor: Theme.info; text: "Allow and switch to Accept edits"; hint: "Edits run freely from now on; commands still ask"
        onClicked: {
            const a = Store.agent(s.data.agentId)
            s.run("allow")
            if (a) Store.setMode(a.id, a.engine === "cmd" ? "accept-edits" : "acceptEdits")
        }
    }
    SheetOption { icon: "message-square"; text: "Deny and tell it why"; onClicked: { s.close(); Nav.openAgent(s.data.agentId) } }
    SheetOption { icon: "messages"; text: "Open chat"; onClicked: { s.close(); Nav.openAgent(s.data.agentId) } }
}
