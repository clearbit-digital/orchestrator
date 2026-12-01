import QtQuick
import Orchestrator

// Small pill label.
Rectangle {
    id: b
    property string text
    property color tint: Theme.textMuted
    property string iconName: ""
    property bool strong: false
    property bool mono: false
    property int pixelSize: 10
    property real maxWidth: 280
    implicitWidth: row.implicitWidth + 12
    implicitHeight: 18
    radius: Theme.rad(5)
    color: Theme.alpha(tint, strong ? 0.22 : 0.13)
    border.color: Theme.alpha(tint, strong ? 0.4 : 0.22)
    border.width: 1

    Row {
        id: row
        anchors.centerIn: parent
        spacing: 4
        Icon {
            visible: b.iconName !== ""
            name: b.iconName
            size: 11
            color: b.tint
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            width: Math.min(implicitWidth, b.maxWidth - 12 - (b.iconName !== "" ? 15 : 0))
            elide: Text.ElideRight
            text: b.text
            color: b.tint
            font.pixelSize: b.pixelSize
            font.weight: Font.DemiBold
            font.family: b.mono ? Theme.fontMono : Theme.fontSans
            font.letterSpacing: b.mono ? 0 : 0.3
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
