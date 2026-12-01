import QtQuick
import Orchestrator

// Keyboard shortcut chip(s): "Ctrl+K" renders as [Ctrl][K].
Row {
    id: k
    property string keys: ""
    property color tint: Theme.textFaint
    property bool onAccent: false
    spacing: 3
    Repeater {
        model: k.keys ? k.keys.split("+") : []
        delegate: Rectangle {
            required property string modelData
            implicitWidth: Math.max(18, label.implicitWidth + 8)
            implicitHeight: 18
            radius: Theme.rad(4)
            color: Theme.flat && !k.onAccent ? "transparent" : Theme.alpha("#ffffff", k.onAccent ? 0.16 : 0.04)
            border.color: k.onAccent ? "transparent" : Theme.border
            Text {
                id: label
                anchors.centerIn: parent
                text: parent.modelData
                color: k.tint
                font.pixelSize: Theme.flat ? 11 : 10
                font.family: Theme.flat ? Theme.fontMono : Theme.fontSans
                font.weight: Font.Medium
            }
        }
    }
}
