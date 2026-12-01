import QtQuick
import OrchestratorMobile

// Your message: right-aligned bubble.
Item {
    id: u
    property string text
    property string meta
    property var when
    implicitHeight: bubble.height + (metaText.visible ? metaText.implicitHeight + 4 : 0)

    Rectangle {
        id: bubble
        anchors.right: parent.right
        width: Math.min(u.width * 0.86, label.implicitWidth + 28)
        height: label.implicitHeight + 20
        radius: 20
        bottomRightRadius: 6
        color: Theme.alpha(Theme.accent, 0.2)
        border.width: 1
        border.color: Theme.alpha(Theme.accent, 0.28)
        Text {
            id: label
            x: 14
            y: 10
            width: Math.min(u.width * 0.86 - 28, implicitWidth)
            text: u.text
            color: Theme.text
            font.pixelSize: Theme.fsBody
            wrapMode: Text.Wrap
            lineHeight: 1.2
        }
    }
    Text {
        id: metaText
        visible: u.meta !== ""
        anchors.right: parent.right
        anchors.top: bubble.bottom
        anchors.topMargin: 4
        text: u.meta
        color: Theme.warning
        font.pixelSize: Theme.fsCaption
    }
}
