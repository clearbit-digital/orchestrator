import QtQuick
import Orchestrator

// Round numeric badge (unread / pending).
Rectangle {
    id: c
    property int count: 0
    property color tint: Theme.accent
    property string iconName: ""
    visible: count > 0
    implicitHeight: 18
    implicitWidth: Math.max(18, row.implicitWidth + 10)
    radius: Theme.rad(9)
    color: Theme.alpha(tint, 0.2)
    border.color: Theme.alpha(tint, 0.35)
    Row {
        id: row
        anchors.centerIn: parent
        spacing: 3
        Icon { visible: c.iconName !== ""; name: c.iconName; size: 10; color: c.tint; anchors.verticalCenter: parent.verticalCenter }
        Text {
            text: c.count > 99 ? "99+" : c.count
            color: c.tint
            font.pixelSize: 10
            font.weight: Font.Bold
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
