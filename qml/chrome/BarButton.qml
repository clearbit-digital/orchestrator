import QtQuick
import QtQuick.Controls
import Orchestrator

// Square icon button of the Mocha window chrome (toolbar, window controls).
AbstractButton {
    id: b
    property string iconName
    property int iconSize: 16
    property int boxWidth: 32
    property int boxHeight: 32
    property bool active: false
    property color hoverBg: Theme.hover
    property color hoverFg: Theme.text
    property string tip: ""

    implicitWidth: boxWidth
    implicitHeight: boxHeight
    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    opacity: enabled ? 1 : 0.35

    background: Rectangle {
        color: b.active ? Theme.selected : b.hovered && b.enabled ? b.hoverBg : "transparent"
        border.width: b.visualFocus ? 1 : 0
        border.color: Theme.accent
    }
    contentItem: Item {
        Icon {
            anchors.centerIn: parent
            name: b.iconName
            size: b.iconSize
            color: b.active ? Theme.accent : b.hovered && b.enabled ? b.hoverFg : Theme.textMuted
        }
    }
    Loader {
        active: b.tip !== "" && b.hovered
        sourceComponent: Tip { visible: true; text: b.tip }
    }
}
