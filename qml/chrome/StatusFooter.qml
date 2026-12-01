import QtQuick
import QtQuick.Layouts
import Orchestrator

// Thin status strip along the bottom of the Mocha window.
Rectangle {
    id: f
    color: Theme.sideBg
    implicitHeight: 30

    Rectangle { anchors.top: parent.top; width: parent.width; height: 1; color: Theme.border }

    component Mono: Text {
        color: Theme.textMuted
        font.family: Theme.fontMono
        font.pixelSize: 11
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        spacing: 16
        Mono { text: Store.view === "agent" ? "agent" : Store.view }
        Mono {
            visible: Store.view === "agent" && App.currentAgent !== null
            color: Theme.text
            text: App.currentAgent ? Theme.statusLabel(App.currentAgent.status).toLowerCase() : ""
        }
        Item { Layout.fillWidth: true }
        Mono { text: "agents: " + App.agents.count }
        Mono { text: Backend.connected ? "server: connected" : "server: offline"; color: Backend.connected ? Theme.textMuted : Theme.warning }
    }
}
