import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

RowLayout {
    id: sl
    property string text
    property string count: ""
    property string actionText: ""
    signal actionClicked()
    spacing: 8
    implicitHeight: 40

    Text {
        text: sl.text
        color: Theme.textFaint
        font.pixelSize: Theme.fsCaption
        font.weight: Font.DemiBold
        font.letterSpacing: 0.8
        font.capitalization: Font.AllUppercase
    }
    Text {
        visible: sl.count !== ""
        text: sl.count
        color: Theme.textDisabled
        font.pixelSize: Theme.fsCaption
    }
    Item { Layout.fillWidth: true }
    Text {
        visible: sl.actionText !== ""
        text: sl.actionText
        color: Theme.accent
        font.pixelSize: Theme.fsSmall
        font.weight: Font.DemiBold
        Pressable { anchors.fill: parent; anchors.margins: -12; showState: false; onClicked: sl.actionClicked() }
    }
}
