import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

Rectangle {
    id: s
    property string label
    property string value
    property color tint: Theme.text
    property string icon
    signal clicked()

    implicitHeight: 76
    radius: Theme.r4
    color: Theme.surface
    border.width: 1
    border.color: Theme.border
    Accessible.role: Accessible.Button
    Accessible.name: label + " " + value

    Pressable { anchors.fill: parent; radius: parent.radius; onClicked: s.clicked() }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.s3
        spacing: 2
        RowLayout {
            spacing: 6
            Icon { name: s.icon; size: 14; color: s.tint }
            Text {
                Layout.fillWidth: true
                text: s.label
                color: Theme.textMuted
                font.pixelSize: Theme.fsCaption
                elide: Text.ElideRight
            }
        }
        Item { Layout.fillHeight: true }
        Text {
            text: s.value
            color: Theme.text
            font.pixelSize: 24
            font.weight: Font.DemiBold
        }
    }
}
