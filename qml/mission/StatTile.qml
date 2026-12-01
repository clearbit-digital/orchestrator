import QtQuick
import QtQuick.Layouts
import Orchestrator

Rectangle {
    id: st
    property string label
    property string value
    property string detail: ""
    property string iconName: ""
    property color tint: Theme.textMuted
    property bool highlight: false
    implicitHeight: 84
    radius: Theme.r5
    color: Theme.surface
    border.color: highlight ? Theme.alpha(tint, 0.45) : Theme.border

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 14
        spacing: 4
        RowLayout {
            spacing: 6
            Icon { name: st.iconName; size: 14; color: st.tint }
            Text { text: st.label; color: Theme.textMuted; font.pixelSize: 12; font.weight: Font.Medium }
        }
        Item { Layout.fillHeight: true }
        RowLayout {
            spacing: 8
            Text {
                text: st.value
                color: Theme.text
                font.pixelSize: 22
                font.weight: Font.DemiBold
                font.letterSpacing: -0.3
            }
            Text {
                Layout.alignment: Qt.AlignBaseline
                text: st.detail
                color: Theme.textFaint
                font.pixelSize: 12
            }
        }
    }
}
