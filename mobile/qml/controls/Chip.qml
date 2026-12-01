import QtQuick
import OrchestratorMobile

// Filter chip (checkable, optional count) or assist chip (icon + label + optional chevron).
Item {
    id: c
    property string text
    property string icon
    property color iconColor: c.checked ? Theme.text : Theme.textMuted
    property bool checked: false
    property int count: -1
    property bool chevron: false
    property color tint: Theme.accent
    signal clicked()

    implicitHeight: 40
    implicitWidth: row.implicitWidth + 24
    Accessible.role: Accessible.Button
    Accessible.name: text

    Rectangle {
        id: bg
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width
        height: 34
        radius: 10
        color: c.checked ? Theme.alpha(c.tint, 0.2) : "transparent"
        border.width: 1
        border.color: c.checked ? Theme.alpha(c.tint, 0.5) : Theme.borderStrong
        Pressable { anchors.fill: parent; radius: parent.radius; onClicked: c.clicked() }
    }
    Row {
        id: row
        anchors.centerIn: bg
        spacing: 6
        Icon { visible: c.icon !== ""; name: c.icon; size: 16; color: c.iconColor; anchors.verticalCenter: parent.verticalCenter }
        Text {
            text: c.text
            color: c.checked ? Theme.text : Theme.textSecondary
            font.pixelSize: Theme.fsSmall
            font.weight: Font.Medium
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            visible: c.count >= 0
            text: c.count
            color: c.checked ? Theme.textSecondary : Theme.textFaint
            font.pixelSize: Theme.fsSmall
            anchors.verticalCenter: parent.verticalCenter
        }
        Icon { visible: c.chevron; name: "chevron-down"; size: 14; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
    }
}
