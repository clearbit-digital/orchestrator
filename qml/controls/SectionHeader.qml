import QtQuick
import QtQuick.Layouts
import Orchestrator

// Small uppercase label with optional trailing content.
Item {
    id: h
    property string text
    property string detail: ""
    default property alias trailing: trail.data
    implicitHeight: 24
    implicitWidth: 200

    Text {
        id: label
        anchors.left: parent.left
        anchors.verticalCenter: parent.verticalCenter
        text: h.text.toUpperCase()
        color: Theme.flat ? Theme.textMuted : Theme.textFaint
        font.pixelSize: Theme.flat ? 11 : 10
        font.weight: Theme.flat ? Font.Medium : Font.DemiBold
        font.letterSpacing: Theme.flat ? 0.9 : 0.9
    }
    Text {
        anchors.left: label.right
        anchors.leftMargin: 6
        anchors.verticalCenter: parent.verticalCenter
        text: h.detail
        visible: h.detail !== ""
        color: Theme.textDisabled
        font.pixelSize: 10
        font.weight: Font.DemiBold
    }
    Row {
        id: trail
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        spacing: 2
    }
}
