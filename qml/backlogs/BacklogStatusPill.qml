pragma ComponentBehavior: Bound
import QtQuick
import Orchestrator

// Backlog item status: proposed (violet, from an agent, awaiting approval) · todo (grey) · running (animated blue)
// · done (green) · failed (red) · skipped (muted).
//   BacklogStatusPill { status: item.status }
Rectangle {
    id: p
    property string status: "todo"
    property bool compact: false             // icon only
    readonly property bool running: status === "running"
    readonly property color tint: colorFor(status)
    readonly property string label: labelFor(status)

    function colorFor(s) {
        switch (s) {
        case "proposed": return Theme.orch
        case "running": return Theme.busy
        case "done": return Theme.success
        case "failed": return Theme.danger
        case "skipped": return Theme.textFaint
        default: return Theme.textMuted
        }
    }
    function labelFor(s) {
        switch (s) {
        case "proposed": return "Proposed"
        case "running": return "Running"
        case "done": return "Done"
        case "failed": return "Failed"
        case "skipped": return "Skipped"
        default: return "To do"
        }
    }
    function iconFor(s) {
        switch (s) {
        case "proposed": return "lightbulb"
        case "done": return "check"
        case "failed": return "x"
        case "skipped": return "skip-forward"
        default: return "circle-dashed"
        }
    }

    implicitWidth: compact ? 20 : row.implicitWidth + 14
    implicitHeight: 20
    radius: Theme.rad(compact ? 10 : 6)
    color: Theme.alpha(tint, status === "skipped" ? 0.06 : status === "todo" ? 0.08 : 0.13)
    border.color: Theme.alpha(tint, status === "todo" || status === "skipped" ? 0.2 : 0.32)
    clip: true

    // moving sheen while running
    Rectangle {
        id: sheen
        visible: p.running
        width: p.width * 0.8
        height: p.height
        property AmbientUse _clock: AmbientUse { active: p.running && p.visible }
        // sweeps across (InOutSine) once every 1.5 s
        x: _clock.active ? -width + (p.width + width) * (0.5 - 0.5 * Math.cos(Math.PI * Ambient.phase(1.5))) : -width
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: Theme.alpha(Theme.busy, 0) }
            GradientStop { position: 0.5; color: Theme.alpha(Theme.busy, 0.28) }
            GradientStop { position: 1; color: Theme.alpha(Theme.busy, 0) }
        }
    }

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 5
        Spinner {
            visible: p.running
            size: 11
            color: Theme.busy
            anchors.verticalCenter: parent.verticalCenter
        }
        Icon {
            visible: !p.running
            name: p.iconFor(p.status)
            size: 11
            color: p.tint
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            visible: !p.compact
            text: p.label
            color: p.status === "todo" ? Theme.textSecondary : p.tint
            font.pixelSize: 11
            font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
