import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Top app bar: optional back button, title + subtitle (or custom `titleItem`), trailing actions.
Rectangle {
    id: bar
    property string title
    property string subtitle
    property color subtitleColor: Theme.textMuted
    property bool back: false
    property bool divider: false
    property Component titleItem: null
    default property alias actions: actionRow.data
    signal backClicked()
    signal titleClicked()

    implicitHeight: Theme.barHeight
    color: Theme.bg

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: bar.back ? 4 : Theme.s4
        anchors.rightMargin: 4
        spacing: 4

        IconButton {
            visible: bar.back
            icon: "arrow-left"
            label: "Back"
            onClicked: bar.backClicked()
        }
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Loader {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                sourceComponent: bar.titleItem ?? defaultTitle
            }
            Component {
                id: defaultTitle
                Column {
                    spacing: 1
                    Text {
                        width: parent.width
                        text: bar.title
                        color: Theme.text
                        font.pixelSize: bar.subtitle !== "" ? Theme.fsLarge : Theme.fsTitle
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        width: parent.width
                        visible: bar.subtitle !== ""
                        text: bar.subtitle
                        color: bar.subtitleColor
                        font.pixelSize: Theme.fsSmall
                        elide: Text.ElideRight
                    }
                }
            }
        }
        Row {
            id: actionRow
            Layout.alignment: Qt.AlignVCenter
        }
    }
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Theme.border
        opacity: bar.divider ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.dur } }
    }
}
