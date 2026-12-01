import QtQuick
import OrchestratorMobile

Column {
    id: es
    property string icon: "check-circle"
    property color iconColor: Theme.success
    property string title
    property string body
    spacing: 10
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        width: 72; height: 72; radius: 36
        color: Theme.alpha(es.iconColor, 0.12)
        Icon { anchors.centerIn: parent; name: es.icon; size: 32; color: es.iconColor }
    }
    Item { width: 1; height: 4 }
    Text {
        anchors.horizontalCenter: parent.horizontalCenter
        text: es.title
        color: Theme.text
        font.pixelSize: Theme.fsLarge
        font.weight: Font.DemiBold
    }
    Text {
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        text: es.body
        visible: text !== ""
        color: Theme.textMuted
        font.pixelSize: Theme.fsLabel
        wrapMode: Text.Wrap
        lineHeight: 1.2
    }
}
