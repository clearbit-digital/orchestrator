import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Collapsed reasoning; tap to read it.
Item {
    id: th
    property string text
    property bool open: false
    implicitHeight: col.implicitHeight

    ColumnLayout {
        id: col
        width: parent.width
        spacing: 6
        Item {
            Layout.fillWidth: true
            implicitHeight: 32
            Pressable { anchors.fill: parent; anchors.margins: -4; radius: 8; onClicked: th.open = !th.open }
            Row {
                anchors.verticalCenter: parent.verticalCenter
                spacing: 8
                Icon { name: "brain"; size: 16; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                Text { text: "Thinking"; color: Theme.textMuted; font.pixelSize: Theme.fsSmall; font.italic: true; anchors.verticalCenter: parent.verticalCenter }
                Icon { name: th.open ? "chevron-up" : "chevron-down"; size: 14; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
            }
        }
        Rectangle {
            visible: th.open
            Layout.fillWidth: true
            implicitHeight: thought.implicitHeight + 4
            color: "transparent"
            Rectangle { width: 2; height: parent.height; radius: 1; color: Theme.border }
            Markdown {
                id: thought
                x: 14
                width: parent.width - 14
                markdown: th.text
                color: Theme.textMuted
                basePx: Theme.fsLabel
            }
        }
    }
}
