import QtQuick
import Orchestrator

Column {
    id: es
    property string iconName: "inbox"
    property string title
    property string body: ""
    width: 340
    spacing: 8

    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        width: 40; height: 40; radius: Theme.rad(11)
        color: Theme.surfaceRaised
        border.color: Theme.border
        Icon { anchors.centerIn: parent; name: es.iconName; size: 18; color: Theme.textMuted }
    }
    Item { width: 1; height: 2 }
    Text {
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        text: es.title
        color: Theme.textSecondary
        font.pixelSize: 14
        font.weight: Font.DemiBold
        wrapMode: Text.Wrap
    }
    Text {
        visible: es.body !== ""
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        text: es.body
        color: Theme.textFaint
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }
}
