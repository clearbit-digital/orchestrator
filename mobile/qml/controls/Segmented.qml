import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Segmented buttons: model = [{ value, label, icon, color }]
Rectangle {
    id: seg
    property var model: []
    property string value
    signal picked(string value)

    // A tap shows at once without assigning `value`, which would replace the caller's binding.
    property string chosen
    property bool hasChosen: false
    onValueChanged: hasChosen = false
    readonly property string shown: hasChosen ? chosen : value

    implicitHeight: 44
    radius: 12
    color: Theme.bg
    border.width: 1
    border.color: Theme.border

    RowLayout {
        anchors.fill: parent
        anchors.margins: 3
        spacing: 3
        Repeater {
            model: seg.model
            Rectangle {
                required property var modelData
                readonly property bool on: seg.shown === modelData.value
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: 9
                color: on ? Theme.surfaceActive : "transparent"
                border.width: on ? 1 : 0
                border.color: Theme.borderStrong
                clip: true
                Row {
                    id: segRow
                    anchors.centerIn: parent
                    spacing: 6
                    Icon {
                        id: segIcon
                        visible: !!modelData.icon
                        name: modelData.icon || ""
                        size: 16
                        color: on ? (modelData.color || Theme.text) : Theme.textFaint
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Text {
                        id: segLabel
                        readonly property real avail: Math.max(0, parent.parent.width - 16 - (segIcon.visible ? segIcon.width + segRow.spacing : 0))
                        text: modelData.label
                        width: Math.min(segMetrics.width, avail)
                        color: on ? Theme.text : Theme.textMuted
                        font.pixelSize: Theme.fsLabel
                        font.weight: on ? Font.DemiBold : Font.Normal
                        fontSizeMode: Text.HorizontalFit
                        minimumPixelSize: 10
                        elide: Text.ElideRight
                        anchors.verticalCenter: parent.verticalCenter
                        TextMetrics {
                            id: segMetrics
                            font: segLabel.font
                            text: segLabel.text
                        }
                    }
                }
                Pressable { anchors.fill: parent; radius: 9; onClicked: { seg.chosen = modelData.value; seg.hasChosen = true; seg.picked(modelData.value) } }
            }
        }
    }
}
