import QtQuick
import Orchestrator

// Cheap layered drop shadow that works on every scene graph backend.
Item {
    id: sh
    property int radius: 12
    property int layers: 7
    property int step: 3
    property real strength: 0.07
    property int offsetY: 6
    anchors.fill: parent
    z: -1
    Repeater {
        model: sh.layers
        Rectangle {
            required property int index
            readonly property int g: (index + 1) * sh.step
            x: -g
            y: -g + sh.offsetY
            width: sh.width + 2 * g
            height: sh.height + 2 * g
            radius: sh.radius + g
            color: Qt.rgba(0, 0, 0, sh.strength)
        }
    }
}
