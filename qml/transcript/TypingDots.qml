import QtQuick
import Orchestrator

Row {
    id: td
    property color tint: Theme.textMuted
    spacing: 4
    property AmbientUse _clock: AmbientUse { active: td.visible }
    Repeater {
        model: 3
        Rectangle {
            required property int index
            // each dot: wait index·160 ms, fade up 320 ms, down 320 ms, rest — a 1.08 s cycle
            readonly property real ms: td._clock.active ? Ambient.phase(1.08) * 1080 - index * 160 : -1
            width: 5; height: 5; radius: Theme.rad(2.5)
            color: td.tint
            opacity: ms < 0 || ms >= 640 ? 0.25 : 0.25 + 0.75 * Math.sin(Math.PI * ms / 640)
        }
    }
}
