import QtQuick
import QtQuick.Controls
import Orchestrator

// Styled checkbox with a label.
CheckBox {
    id: cb
    property color tint: Theme.accent
    property int pixelSize: 12
    hoverEnabled: true
    padding: 0
    spacing: 8
    indicator: Rectangle {
        implicitWidth: 16
        implicitHeight: 16
        x: cb.leftPadding
        y: (cb.height - height) / 2
        radius: Theme.rad(4)
        color: cb.checked ? cb.tint : (cb.hovered ? Theme.surfaceActive : Theme.surfaceRaised)
        border.color: cb.checked ? cb.tint : cb.hovered ? Theme.textFaint : Theme.borderStrong
        border.width: 1.5
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
        Icon { anchors.centerIn: parent; visible: cb.checked; name: "check"; size: 11; color: Theme.accentText }
    }
    contentItem: Text {
        text: cb.text
        color: cb.checked ? Theme.text : Theme.textSecondary
        font.pixelSize: cb.pixelSize
        leftPadding: cb.indicator.width + cb.spacing
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
