import QtQuick
import QtQuick.Controls
import Orchestrator

// Inline clickable chip (meta rows, toolbars).
AbstractButton {
    id: c
    property string iconName: ""
    property color tint: Theme.textMuted
    property color textColor: hovered ? Theme.text : Theme.textSecondary
    property bool mono: false
    property bool showChevron: false
    property string tip: ""
    property int pixelSize: 12
    property real maxWidth: 320
    implicitHeight: 24
    implicitWidth: row.implicitWidth + 14
    hoverEnabled: true

    contentItem: Item {
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 5
            Icon {
                visible: c.iconName !== ""
                name: c.iconName
                size: 13
                color: c.tint
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                width: Math.min(implicitWidth, c.maxWidth - 14 - (c.iconName !== "" ? 18 : 0) - (c.showChevron ? 17 : 0))
                elide: Text.ElideRight
                text: c.text
                color: c.textColor
                font.pixelSize: c.pixelSize
                font.family: c.mono ? Theme.fontMono : Theme.fontSans
                anchors.verticalCenter: parent.verticalCenter
            }
            Icon {
                visible: c.showChevron
                name: "chevron-down"
                size: 12
                color: Theme.textFaint
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }
    background: Rectangle {
        radius: Theme.r2
        color: c.down ? Theme.pressed : c.hovered ? Theme.hover : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }
    Tip { visible: c.tip !== "" && c.hovered; text: c.tip }
}
