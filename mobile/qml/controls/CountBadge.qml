import QtQuick
import OrchestratorMobile

Rectangle {
    property int count: 0
    property color textColor: "#15161b"
    implicitWidth: Math.max(18, label.implicitWidth + 10)
    implicitHeight: 18
    width: implicitWidth
    height: implicitHeight
    radius: 9
    color: Theme.warning
    Text {
        id: label
        anchors.centerIn: parent
        text: count > 99 ? "99+" : count
        color: parent.textColor
        font.pixelSize: 11
        font.weight: Font.Bold
    }
}
