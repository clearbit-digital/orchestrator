import QtQuick
import QtQuick.Controls
import Orchestrator

Switch {
    id: s
    hoverEnabled: true
    padding: 0
    spacing: 10
    indicator: Rectangle {
        implicitWidth: Theme.flat ? 38 : 32
        implicitHeight: Theme.flat ? 20 : 18
        x: s.leftPadding
        y: (s.height - height) / 2
        radius: Theme.rad(9)
        color: s.checked ? Theme.accent : Theme.flat ? Theme.track : Theme.surfaceActive
        border.width: Theme.flat ? 0 : 1
        border.color: s.checked ? Theme.alpha("#ffffff", 0.1) : Theme.borderStrong
        Behavior on color { ColorAnimation { duration: Theme.dur } }
        Rectangle {
            width: 14; height: 14; radius: Theme.rad(7)
            readonly property int inset: Theme.flat ? 3 : 2
            y: inset
            x: s.checked ? parent.width - width - inset : inset
            color: s.checked ? Theme.accentText : Theme.flat ? Theme.textMuted : "#ffffff"
            Behavior on x { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
        }
    }
    contentItem: Text {
        text: s.text
        color: Theme.text
        font.pixelSize: 13
        leftPadding: s.indicator.width + s.spacing
        verticalAlignment: Text.AlignVCenter
        wrapMode: Text.Wrap
    }
}
