import QtQuick
import OrchestratorMobile

// Switch (52 × 32).
Item {
    id: tg
    property bool checked: false
    signal toggled(bool checked)

    // A tap shows at once without assigning `checked`, which would replace the caller's binding
    // (checked: s.worktree) and leave the switch out of step when that changes elsewhere.
    property bool tapped: false
    property bool hasTapped: false
    onCheckedChanged: hasTapped = false
    readonly property bool on: hasTapped ? tapped : checked
    function toggle() { tapped = !on; hasTapped = true; toggled(tapped) }
    implicitWidth: 52
    implicitHeight: 32
    Accessible.role: Accessible.CheckBox
    Accessible.checked: on

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: tg.on ? Theme.accent : Theme.surfaceActive
        border.width: tg.on ? 0 : 2
        border.color: Theme.textFaint
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
        Rectangle {
            width: tg.on ? 24 : 16
            height: width
            radius: width / 2
            anchors.verticalCenter: parent.verticalCenter
            x: tg.on ? parent.width - width - 4 : 8
            color: tg.on ? Theme.accentText : Theme.textFaint
            Behavior on x { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
            Behavior on width { NumberAnimation { duration: Theme.dur } }
        }
    }
    MouseArea {
        anchors.fill: parent
        anchors.margins: -8
        onClicked: tg.toggle()
    }
}
