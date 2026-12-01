import QtQuick
import OrchestratorMobile

// Touch area with a pressed state layer. Cancels on flick, so it is safe inside lists.
MouseArea {
    id: area
    property real radius: 0
    property color stateColor: Theme.pressed
    property bool showState: true
    hoverEnabled: false
    pressAndHoldInterval: 450

    Rectangle {
        anchors.fill: parent
        radius: area.radius
        color: area.stateColor
        opacity: area.showState && area.pressed ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
    }
}
