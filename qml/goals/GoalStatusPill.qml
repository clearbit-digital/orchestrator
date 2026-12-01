pragma ComponentBehavior: Bound
import QtQuick
import Orchestrator

// Goal status: active (pulsing blue) · paused (amber) · done (green) · stopped (muted).
//   GoalStatusPill { status: goal.status }
Rectangle {
    id: p
    property string status: "active"
    readonly property color tint: tintFor(status)

    function tintFor(s) {
        switch (s) {
        case "active": return Theme.busy
        case "paused": return Theme.warning
        case "done": return Theme.success
        default: return Theme.textFaint
        }
    }
    function labelFor(s) {
        switch (s) {
        case "active": return "Active"
        case "paused": return "Paused"
        case "done": return "Done"
        case "stopped": return "Stopped"
        default: return s
        }
    }

    implicitWidth: row.implicitWidth + 14
    implicitHeight: 20
    radius: Theme.rad(10)
    color: Theme.alpha(tint, status === "stopped" ? 0.08 : 0.13)
    border.color: Theme.alpha(tint, 0.3)

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 6
        StatusDot {
            visible: p.status === "active"
            status: "busy"
            size: 6
            anchors.verticalCenter: parent.verticalCenter
        }
        Icon {
            visible: p.status !== "active"
            name: p.status === "paused" ? "pause" : p.status === "done" ? "check" : "square"
            size: 10
            color: p.tint
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: p.labelFor(p.status)
            color: p.tint
            font.pixelSize: 11
            font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
