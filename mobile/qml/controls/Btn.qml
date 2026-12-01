import QtQuick
import OrchestratorMobile

// Button variants: "filled" (primary), "tonal", "outlined", "text", "danger".
Item {
    id: b
    property string text
    property string icon
    property string variant: "filled"
    property color tint: Theme.accent
    property bool compact: false
    signal clicked()

    readonly property bool isFilled: variant === "filled" || variant === "danger"
    readonly property color base: variant === "danger" ? Theme.danger : tint
    readonly property color fg: isFilled ? Theme.accentText
                              : variant === "tonal" ? Theme.mix(base, Theme.text, 0.55)
                              : variant === "text" ? Theme.mix(base, Theme.text, 0.25) : Theme.textSecondary

    implicitHeight: Theme.touch
    implicitWidth: row.implicitWidth + (compact ? 28 : 40)
    opacity: enabled ? 1 : 0.4
    Accessible.role: Accessible.Button
    Accessible.name: text

    Rectangle {
        id: bg
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width
        height: b.compact ? 36 : 40
        radius: height / 2
        color: b.isFilled ? b.base : b.variant === "tonal" ? Theme.alpha(b.base, 0.16) : "transparent"
        border.width: b.variant === "outlined" ? 1 : 0
        border.color: Theme.borderStrong
        Pressable {
            anchors.fill: parent
            radius: parent.radius
            stateColor: b.isFilled ? "#26000000" : Theme.pressed
            onClicked: b.clicked()
        }
    }
    Row {
        id: row
        anchors.centerIn: bg
        spacing: 8
        Icon { visible: b.icon !== ""; name: b.icon; size: 18; color: b.fg; anchors.verticalCenter: parent.verticalCenter }
        Text {
            text: b.text
            color: b.fg
            font.pixelSize: Theme.fsLabel
            font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }
}
