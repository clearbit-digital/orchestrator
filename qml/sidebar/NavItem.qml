import QtQuick
import Orchestrator

// Sidebar navigation row.
MouseArea {
    id: n
    property string iconName
    property string text
    property bool active: false
    property int badge: 0
    property color badgeTint: Theme.warning
    property string shortcut: ""
    property color iconTint: active ? (Theme.flat ? Theme.accent : Theme.text) : Theme.textMuted
    implicitHeight: 32
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor

    Rectangle {
        anchors.fill: parent
        radius: Theme.r2 + 1
        color: n.active ? Theme.selected : n.containsMouse ? Theme.hover : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }
    Icon {
        id: ic
        x: 10
        anchors.verticalCenter: parent.verticalCenter
        name: n.iconName
        size: 16
        color: n.iconTint
    }
    Text {
        anchors.left: ic.right
        anchors.leftMargin: 10
        anchors.right: tail.left
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        text: n.text
        color: n.active || (Theme.flat && n.containsMouse) ? Theme.text : Theme.flat ? Theme.textMuted : Theme.textSecondary
        font.pixelSize: 13
        font.weight: Theme.flat ? Font.Normal : n.active ? Font.DemiBold : Font.Medium
        elide: Text.ElideRight
    }
    Row {
        id: tail
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6
        CountBadge { count: n.badge; tint: n.badgeTint; anchors.verticalCenter: parent.verticalCenter }
        Kbd {
            visible: n.shortcut !== "" && n.containsMouse
            keys: n.shortcut
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
