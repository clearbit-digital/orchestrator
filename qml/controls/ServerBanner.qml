import QtQuick
import QtQuick.Layouts
import Orchestrator

// Shown while the window has no connection to orchestrator-server (Backend): reconnecting after
// the server was replaced by a newer build or restarted, or why it can't. What's on screen stays
// as it was meanwhile; the agents keep running in the server.
Rectangle {
    id: sb
    readonly property bool shown: Backend.state !== "connected" && Backend.state !== "connecting"
    readonly property bool trouble: Backend.state === "failed" || Backend.state === "outdated"
    visible: shown
    width: Math.min(row.implicitWidth + 28, parent ? parent.width - 32 : 600)
    height: Math.max(40, row.implicitHeight + 16)
    radius: Theme.r4
    color: Theme.surfaceRaised
    border.color: Theme.alpha(trouble ? Theme.danger : Theme.warning, 0.5)

    // keeps clicks from reaching what's underneath while the UI can't act on them
    MouseArea { anchors.fill: parent; hoverEnabled: true }

    RowLayout {
        id: row
        anchors.centerIn: parent
        width: Math.min(implicitWidth, sb.width - 28)
        spacing: 10
        Spinner { visible: !sb.trouble; color: Theme.warning }
        Icon { visible: sb.trouble; name: "alert-triangle"; size: 15; color: Theme.danger }
        Text {
            Layout.maximumWidth: 640
            text: Backend.message || "Reconnecting to the Orchestrator server…"
            color: Theme.text
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        Btn {
            visible: Backend.state === "failed"
            small: true
            text: "Retry"
            onClicked: Backend.retry()
        }
    }
}
