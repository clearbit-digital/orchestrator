import QtQuick
import OrchestratorMobile

// 48 dp round icon button, with an optional count badge.
Item {
    id: b
    property string icon
    property color color: Theme.textSecondary
    property int iconSize: 24
    property int badge: 0
    property color badgeColor: Theme.warning
    property color badgeTextColor: "#15161b"
    property bool filled: false
    property color fillColor: Theme.surfaceRaised
    property string label: ""       // accessibility
    signal clicked()

    implicitWidth: Theme.touch
    implicitHeight: Theme.touch
    opacity: enabled ? 1 : 0.4
    Accessible.role: Accessible.Button
    Accessible.name: label

    Rectangle {
        anchors.centerIn: parent
        width: 40; height: 40; radius: 20
        color: b.filled ? b.fillColor : "transparent"
    }
    Pressable {
        anchors.centerIn: parent
        width: 40; height: 40; radius: 20
        onClicked: b.clicked()
    }
    Icon { anchors.centerIn: parent; name: b.icon; size: b.iconSize; color: b.color }
    CountBadge {
        visible: b.badge > 0
        count: b.badge
        color: b.badgeColor
        textColor: b.badgeTextColor
        x: parent.width / 2 + 4
        y: 6
    }
}
