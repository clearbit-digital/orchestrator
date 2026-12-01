import QtQuick
import QtQuick.Controls
import Orchestrator

// Single-line text input.
TextField {
    id: f
    property string iconName: ""
    property bool invalid: false
    property bool mono: false
    property bool flat: false
    implicitHeight: Theme.controlHeight
    leftPadding: iconName !== "" ? 32 : 10
    rightPadding: 10
    topPadding: 0
    bottomPadding: 0
    verticalAlignment: TextInput.AlignVCenter
    color: Theme.text
    placeholderTextColor: Theme.textFaint
    selectionColor: Theme.alpha(Theme.accent, 0.45)
    selectedTextColor: Theme.text
    font.pixelSize: 13
    font.family: mono ? Theme.fontMono : Theme.fontSans
    selectByMouse: true
    hoverEnabled: true

    background: Rectangle {
        radius: Theme.r2
        color: f.flat ? "transparent" : (f.activeFocus ? Theme.fieldFocus : Theme.field)
        border.width: f.flat ? 0 : 1
        border.color: f.invalid ? Theme.alpha(Theme.danger, 0.7)
                    : f.activeFocus ? (Theme.flat ? Theme.accent : Theme.alpha(Theme.accent, 0.8))
                    : f.hovered ? Theme.borderStrong : Theme.border
        Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
        Rectangle {
            // soft focus ring
            visible: f.activeFocus && !f.flat && !Theme.flat
            anchors.fill: parent
            anchors.margins: -3
            radius: Theme.r2 + 3
            color: "transparent"
            border.width: 3
            border.color: Theme.alpha(f.invalid ? Theme.danger : Theme.accent, 0.16)
        }
        Icon {
            visible: f.iconName !== ""
            name: f.iconName
            size: 15
            color: f.activeFocus ? Theme.textSecondary : Theme.textFaint
            anchors.left: parent.left
            anchors.leftMargin: 10
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
