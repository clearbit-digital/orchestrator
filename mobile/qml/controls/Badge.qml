import QtQuick
import OrchestratorMobile

// Small tinted label: engine (CC / CMD), role, tier.
Rectangle {
    property string text
    property color tint: Theme.textMuted
    property bool mono: true
    implicitWidth: label.implicitWidth + 10
    implicitHeight: 18
    radius: 5
    color: Theme.alpha(tint, 0.16)
    Text {
        id: label
        anchors.centerIn: parent
        text: parent.text
        color: Theme.mix(parent.tint, Theme.text, 0.15)
        font.pixelSize: 11
        font.weight: Font.DemiBold
        font.letterSpacing: 0.4
        font.capitalization: Font.AllUppercase
    }
}
