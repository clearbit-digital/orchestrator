import QtQuick
import OrchestratorMobile

// Monospace inset box. With `diff`, lines starting with + / - are tinted like a diff.
// Lines stay whole and scroll sideways: wrapping them splits tokens and misaligns a diff.
Rectangle {
    id: box
    property string text
    property bool diff: false
    property int maxLines: 8
    property color textColor: Theme.codeText
    readonly property var lines: text.split("\n")
    readonly property bool clipped: lines.length > maxLines

    implicitHeight: col.implicitHeight + 16 + (clipped ? 18 : 0)
    radius: Theme.r2
    color: Theme.bgInset
    border.width: 1
    border.color: Theme.borderSoft
    clip: true

    Flickable {
        id: flick
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.topMargin: 8
        anchors.bottomMargin: box.clipped ? 22 : 8
        contentWidth: col.implicitWidth
        contentHeight: col.implicitHeight
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        interactive: contentWidth > width + 1

        Column {
            id: col
            spacing: 0
            Repeater {
                model: box.lines.slice(0, box.maxLines)
                Rectangle {
                    required property string modelData
                    readonly property string sign: box.diff ? modelData.charAt(0) : ""
                    width: Math.max(line.implicitWidth + 20, flick.width)
                    height: Math.max(line.implicitHeight, 14) + 2
                    color: sign === "+" ? Theme.alpha(Theme.success, 0.12) : sign === "-" ? Theme.alpha(Theme.danger, 0.12) : "transparent"
                    Text {
                        id: line
                        x: 10
                        y: 1
                        text: modelData.length > 0 ? modelData : " "
                        color: parent.sign === "+" ? "#7ee2a8" : parent.sign === "-" ? "#ff8f8f" : box.textColor
                        font.family: Theme.fontMono
                        font.pixelSize: 12
                        wrapMode: Text.NoWrap
                    }
                }
            }
        }
    }
    Rectangle {
        visible: flick.contentWidth > flick.width + 2 && flick.contentX < flick.contentWidth - flick.width - 2
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.bottomMargin: box.clipped ? 22 : 0
        width: 22
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0.0; color: Theme.alpha(Theme.bgInset, 0) }
            GradientStop { position: 1.0; color: Theme.bgInset }
        }
    }
    Text {
        visible: box.clipped
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 6
        x: 10
        text: "+" + (box.lines.length - box.maxLines) + " more lines"
        color: Theme.textFaint
        font.pixelSize: Theme.fsCaption
    }
}
