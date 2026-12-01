import QtQuick
import Orchestrator

Icon {
    id: sp
    name: "loader"
    size: 14
    color: Theme.busy
    property AmbientUse _clock: AmbientUse { active: sp.visible }
    rotation: _clock.active ? Ambient.phase(0.9) * 360 : 0
}
