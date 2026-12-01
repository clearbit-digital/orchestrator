import QtQuick
import QtQuick.Controls
import Orchestrator

// Text button. variant: primary | secondary | ghost | danger | tinted
Button {
    id: c
    property string variant: "secondary"
    property string iconName: ""
    property bool trailingIcon: false
    property bool small: false
    property color tint: Theme.accent
    property string shortcutHint: ""
    property string tipText: ""
    property bool busyIndicator: false

    readonly property color fg: {
        if (variant === "primary") return Theme.accentText
        if (variant === "danger") return Theme.danger
        if (variant === "tinted") return tint
        if (variant === "ghost") return hovered ? Theme.text : Theme.textSecondary
        return Theme.text
    }

    implicitHeight: small ? Theme.smallControlHeight : Theme.flat && !Theme.compact ? 34 : Theme.controlHeight
    implicitWidth: Math.max(implicitHeight, implicitContentWidth + leftPadding + rightPadding)
    leftPadding: small ? 9 : 12
    rightPadding: small ? 9 : 12
    topPadding: 0
    bottomPadding: 0
    hoverEnabled: true
    focusPolicy: Qt.TabFocus
    font.pixelSize: small ? 12 : 13
    font.weight: Font.Medium
    opacity: enabled ? 1 : 0.42
    Behavior on opacity { NumberAnimation { duration: Theme.dur } }

    contentItem: Item {
        // from the label's natural width, so the label can elide to what the button actually gets
        readonly property real chrome: (spin.visible ? spin.width + row.spacing : 0) + (icon.visible ? icon.width + row.spacing : 0)
                                       + (kbd.visible ? kbd.width + row.spacing : 0) - (label.visible ? 0 : row.spacing)
        implicitWidth: chrome + (label.visible ? label.implicitWidth : 0)
        implicitHeight: row.implicitHeight
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 6
            layoutDirection: c.trailingIcon ? Qt.RightToLeft : Qt.LeftToRight
            Spinner {
                id: spin
                visible: c.busyIndicator
                size: c.small ? 12 : 14
                color: c.fg
                anchors.verticalCenter: parent.verticalCenter
            }
            Icon {
                id: icon
                visible: c.iconName !== "" && !c.busyIndicator
                name: c.iconName
                size: c.small ? 13 : 15
                color: c.fg
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                id: label
                visible: c.text !== ""
                width: Math.min(implicitWidth, Math.max(0, c.availableWidth - parent.parent.chrome))
                text: c.text
                font: c.font
                elide: Text.ElideRight
                color: c.fg
                anchors.verticalCenter: parent.verticalCenter
            }
            Kbd {
                id: kbd
                visible: c.shortcutHint !== ""
                keys: c.shortcutHint
                tint: c.variant === "primary" ? Theme.alpha(Theme.accentText, 0.85) : Theme.textFaint
                onAccent: c.variant === "primary"
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    background: Rectangle {
        radius: Theme.r2
        color: {
            const v = c.variant
            if (v === "primary")
                return c.down ? Theme.accentPressed : c.hovered ? Theme.accentHover : Theme.accent
            if (v === "danger")
                return Theme.alpha(Theme.danger, c.down ? 0.26 : c.hovered ? 0.2 : 0.12)
            if (v === "tinted")
                return Theme.alpha(c.tint, c.down ? 0.28 : c.hovered ? 0.22 : 0.14)
            if (v === "ghost")
                return c.down ? Theme.pressed : c.hovered ? Theme.hover : "transparent"
            return c.down ? Theme.surfaceActive : c.hovered ? Theme.controlHover : Theme.controlBg
        }
        border.width: c.variant === "ghost" ? 0 : 1
        border.color: {
            const v = c.variant
            if (c.visualFocus) return Theme.accent
            if (v === "primary") return Theme.flat ? Theme.accent : Theme.alpha(Theme.accentText, 0.12)
            if (v === "danger") return Theme.alpha(Theme.danger, 0.3)
            if (v === "tinted") return Theme.alpha(c.tint, 0.3)
            return c.hovered && !Theme.flat ? Theme.borderStrong : Theme.border
        }
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }

    Tip {
        visible: c.tipText !== "" && c.hovered
        text: c.tipText
    }
}
