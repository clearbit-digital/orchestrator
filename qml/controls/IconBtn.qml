import QtQuick
import QtQuick.Controls
import Orchestrator

// Square icon-only button with tooltip.
AbstractButton {
    id: c
    property string iconName
    property string tip: ""
    property string shortcut: ""
    property int iconSize: 16
    property int boxSize: 28
    property bool active: false
    property color iconColor: active ? Theme.text : hovered ? Theme.text : Theme.textMuted
    property color hoverColor: Theme.hover

    implicitWidth: boxSize
    implicitHeight: boxSize
    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    opacity: enabled ? 1 : 0.4

    contentItem: Item {
        Icon {
            anchors.centerIn: parent
            name: c.iconName
            size: c.iconSize
            color: c.iconColor
            Behavior on color { ColorAnimation { duration: Theme.durFast } }
        }
    }
    background: Rectangle {
        radius: Theme.r2
        color: c.down ? Theme.pressed : c.active ? Theme.selected : c.hovered ? c.hoverColor : "transparent"
        border.width: c.visualFocus ? 1 : 0
        border.color: Theme.accent
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }
    // The tooltip popup is built only while hovered: a transcript row has several of these buttons.
    Loader {
        active: c.tip !== "" && c.hovered
        sourceComponent: Tip {
            visible: true
            text: c.tip
            shortcut: c.shortcut
        }
    }
}
