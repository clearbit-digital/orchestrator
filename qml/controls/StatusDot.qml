import QtQuick
import Orchestrator

// Status indicator: pulses while busy/starting, slow breathe while waiting.
Item {
    id: d
    property string status: "idle"
    property int size: 8
    readonly property color tint: Theme.statusColor(status)
    readonly property bool pulsing: status === "busy" || status === "starting" || status === "waiting"
    implicitWidth: size
    implicitHeight: size

    property AmbientUse _clock: AmbientUse { active: d.pulsing && d.visible }
    Rectangle {
        id: ring
        // an expanding, fading ring (OutCubic) every period, then a short rest
        readonly property real dur: d.status === "waiting" ? 1.6 : 1.2
        readonly property real p: d._clock.active ? Math.min(1, Ambient.phase(dur + 0.25) * (dur + 0.25) / dur) : 1
        readonly property real e: 1 - Math.pow(1 - p, 3)
        anchors.centerIn: parent
        width: d.size; height: d.size; radius: Theme.rad(width / 2)
        color: "transparent"
        border.color: d.tint
        border.width: 1.5
        visible: d.pulsing
        scale: 1 + 1.6 * e
        opacity: p >= 1 ? 0 : 0.7 * (1 - e)
    }
    Rectangle {
        anchors.centerIn: parent
        width: d.size; height: d.size; radius: Theme.rad(width / 2)
        readonly property bool hollow: d.status === "stopped" || d.status === "queued"
        color: hollow ? "transparent" : d.tint
        border.color: d.tint
        border.width: hollow ? 1.5 : 0
        Behavior on color { ColorAnimation { duration: Theme.dur } }
    }
}
