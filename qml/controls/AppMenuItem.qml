import QtQuick
import QtQuick.Controls
import Orchestrator

MenuItem {
    id: mi
    property string iconName: ""
    property bool danger: false
    property string shortcutText: ""
    property string hint: ""
    implicitHeight: hint !== "" ? 42 : 30
    leftPadding: 14
    rightPadding: 12
    hoverEnabled: true
    readonly property color fg: !enabled ? Theme.textDisabled : danger ? Theme.danger : Theme.text

    contentItem: Item {
        implicitHeight: 20
        Icon {
            id: ic
            visible: mi.iconName !== ""
            name: mi.iconName
            size: 15
            color: mi.danger ? Theme.danger : mi.highlighted ? Theme.text : Theme.textMuted
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
        }
        Column {
            anchors.left: mi.iconName !== "" ? ic.right : parent.left
            anchors.leftMargin: mi.iconName !== "" ? 10 : 0
            anchors.right: tail.left
            anchors.rightMargin: 8
            anchors.verticalCenter: parent.verticalCenter
            spacing: 1
            Text {
                width: parent.width
                text: mi.text
                color: mi.fg
                font.pixelSize: 13
                elide: Text.ElideRight
            }
            Text {
                visible: mi.hint !== ""
                width: parent.width
                text: mi.hint
                color: Theme.textFaint
                font.pixelSize: 11
                elide: Text.ElideRight
            }
        }
        Row {
            id: tail
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            spacing: 6
            Kbd { visible: mi.shortcutText !== ""; keys: mi.shortcutText; anchors.verticalCenter: parent.verticalCenter }
            Icon { visible: mi.checkable && mi.checked; name: "check"; size: 14; color: Theme.accent; anchors.verticalCenter: parent.verticalCenter }
            Icon { visible: mi.subMenu !== null; name: "chevron-right"; size: 14; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
        }
    }
    indicator: null
    arrow: null
    background: Rectangle {
        x: 5
        width: mi.width - 10
        height: mi.height
        radius: Theme.rad(5)
        color: mi.highlighted ? (mi.danger ? Theme.alpha(Theme.danger, 0.14) : Theme.selected) : "transparent"
    }
}
