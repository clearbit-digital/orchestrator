import QtQuick
import OrchestratorMobile

Rectangle {
    id: dot
    property string status
    property color ring: Theme.bg
    property int dotSize: 10
    width: dotSize + 4
    height: width
    radius: width / 2
    color: ring
    Rectangle {
        id: core
        anchors.centerIn: parent
        width: dot.dotSize
        height: width
        radius: width / 2
        color: Theme.statusColor(dot.status)
        SequentialAnimation on opacity {
            running: dot.status === "busy" && dot.visible
            loops: Animation.Infinite
            alwaysRunToEnd: true
            NumberAnimation { to: 0.35; duration: 700; easing.type: Easing.InOutQuad }
            NumberAnimation { to: 1; duration: 700; easing.type: Easing.InOutQuad }
        }
    }
}
