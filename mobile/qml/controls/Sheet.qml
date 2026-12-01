import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Modal bottom sheet: slides up, drag the handle (or tap the scrim) to dismiss. On wide screens it
// stays a bottom sheet but at most 640 dp wide, centred. Children go into a scrolling column.
Popup {
    id: sheet
    property string title
    property string subtitle
    property real maxHeightRatio: 0.92
    property bool fullHeight: false
    property real slide: 1          // 0 = shown, 1 = off screen (driven by the transitions)
    property real dragY: 0
    default property alias content: body.data
    property alias footer: footerSlot.data
    property alias flickable: flick

    parent: Overlay.overlay
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    width: Math.min(parent ? parent.width : 400, 640)
    x: parent ? (parent.width - width) / 2 : 0
    readonly property real maxH: parent ? parent.height * maxHeightRatio - Nav.safeTop : 600
    height: fullHeight ? maxH : Math.min(maxH, column.implicitHeight)
    y: parent ? parent.height - height : 0
    background: null

    Overlay.modal: Rectangle { color: Theme.scrim; opacity: 1 - sheet.slide }

    enter: Transition { NumberAnimation { property: "slide"; from: 1; to: 0; duration: Theme.durSlow; easing.type: Easing.OutCubic } }
    exit: Transition { NumberAnimation { property: "slide"; to: 1; duration: Theme.dur; easing.type: Easing.InCubic } }
    onClosed: dragY = 0

    NumberAnimation { id: snapBack; target: sheet; property: "dragY"; to: 0; duration: Theme.dur; easing.type: Easing.OutCubic }

    contentItem: Item {
        transform: Translate { y: sheet.slide * sheet.height + Math.max(0, sheet.dragY) }

        Rectangle {
            anchors.fill: parent
            anchors.bottomMargin: -Theme.rSheet
            radius: Theme.rSheet
            color: Theme.surfaceRaised
            border.width: 1
            border.color: Theme.border
        }

        ColumnLayout {
            id: column
            anchors.fill: parent
            spacing: 0

            // drag handle
            Item {
                Layout.fillWidth: true
                Layout.preferredHeight: 22
                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 10
                    width: 36; height: 4; radius: 2
                    color: Theme.borderStrong
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s6
                Layout.rightMargin: Theme.s6
                Layout.topMargin: 6
                Layout.bottomMargin: Theme.s3
                visible: sheet.title !== ""
                spacing: 2
                Text {
                    Layout.fillWidth: true
                    text: sheet.title
                    color: Theme.text
                    font.pixelSize: Theme.fsTitle
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    visible: sheet.subtitle !== ""
                    text: sheet.subtitle
                    color: Theme.textMuted
                    font.pixelSize: Theme.fsSmall
                    wrapMode: Text.Wrap
                }
            }
            Flickable {
                id: flick
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: body.implicitHeight
                contentHeight: body.implicitHeight
                clip: true
                interactive: contentHeight > height + 1
                boundsBehavior: Theme.flickBounds
                flickDeceleration: Theme.flickDeceleration
                maximumFlickVelocity: Theme.maximumFlickVelocity
                synchronousDrag: true
                ColumnLayout {
                    id: body
                    width: flick.width
                    spacing: 0
                }
            }
            ColumnLayout {
                id: footerSlot
                Layout.fillWidth: true
                Layout.leftMargin: Theme.s4
                Layout.rightMargin: Theme.s4
                Layout.topMargin: children.length > 0 ? Theme.s2 : 0
                spacing: 0
            }
            Item { Layout.preferredHeight: Theme.s3 + Nav.safeBottom + Nav.keyboardInset }
        }

        // dragging the top area pulls the sheet down
        Item {
            width: parent.width
            height: 56
            DragHandler {
                target: null
                xAxis.enabled: false
                onTranslationChanged: sheet.dragY = translation.y
                onActiveChanged: {
                    if (active) return
                    if (sheet.dragY > 90) sheet.close()
                    else snapBack.start()
                }
            }
        }
    }
}
