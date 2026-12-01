import QtQuick
import OrchestratorMobile

// Thin progress bar; `projected` draws a fainter segment beyond `value`.
Item {
    property real value: 0
    property real projected: 0
    property color color: Theme.accent
    implicitHeight: 6
    Rectangle { anchors.fill: parent; radius: height / 2; color: Theme.surfaceActive }
    Rectangle {
        visible: parent.projected > parent.value
        height: parent.height
        width: parent.width * Math.min(1, parent.projected)
        radius: height / 2
        color: Theme.alpha(parent.color, 0.3)
    }
    Rectangle {
        height: parent.height
        width: Math.max(height, parent.width * Math.min(1, parent.value))
        radius: height / 2
        color: parent.color
    }
}
