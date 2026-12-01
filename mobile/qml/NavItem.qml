import QtQuick
import OrchestratorMobile

// Destination in the bottom navigation / rail: icon in an active pill, label, badge.
Item {
    id: ni
    property var tab
    property int badge: 0
    readonly property bool current: Nav.tab === tab.key
    implicitWidth: 80
    implicitHeight: 64
    Accessible.role: Accessible.PageTab
    Accessible.name: tab.label + (badge > 0 ? ", " + badge : "")

    MouseArea {
        anchors.fill: parent
        onClicked: {
            if (ni.current && ni.tab.key === "agents") Nav.agentFilter = "all"
            Nav.tab = ni.tab.key
        }
    }
    Rectangle {
        id: pill
        anchors.horizontalCenter: parent.horizontalCenter
        y: 10
        width: ni.current ? 60 : 32
        height: 32
        radius: 16
        color: ni.current ? Theme.alpha(Theme.accent, 0.22) : "transparent"
        Behavior on width { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
        Icon {
            anchors.centerIn: parent
            name: ni.tab.icon
            size: 22
            color: ni.current ? Theme.text : Theme.textMuted
        }
    }
    CountBadge {
        visible: ni.badge > 0
        count: ni.badge
        color: ni.tab.key === "agents" ? Theme.accent : Theme.warning
        textColor: ni.tab.key === "agents" ? Theme.accentText : "#15161b"
        x: pill.x + pill.width / 2 + 4
        y: 4
    }
    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 46
        text: ni.tab.label
        color: ni.current ? Theme.text : Theme.textMuted
        font.pixelSize: Theme.fsCaption
        font.weight: ni.current ? Font.DemiBold : Font.Medium
    }
}
