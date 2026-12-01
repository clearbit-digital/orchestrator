import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Current project in a top bar; tap to switch.
Item {
    id: pb
    readonly property var project: (Store.rev, Store.projectOf(Store.project))
    implicitHeight: 48
    implicitWidth: row.implicitWidth + 16

    Pressable {
        width: row.implicitWidth + 16
        height: 44
        anchors.verticalCenter: parent.verticalCenter
        x: -8
        radius: 12
        onClicked: Nav.openSheet("project")
    }
    RowLayout {
        id: row
        anchors.verticalCenter: parent.verticalCenter
        spacing: 10
        Rectangle {
            implicitWidth: 32; implicitHeight: 32; radius: 9
            color: pb.project ? Theme.alpha(pb.project.color, 0.18) : Theme.surfaceActive
            border.width: 1
            border.color: pb.project ? Theme.alpha(pb.project.color, 0.4) : Theme.borderStrong
            Text {
                anchors.centerIn: parent
                visible: pb.project !== null
                text: pb.project ? pb.project.letter : ""
                color: pb.project ? pb.project.color : Theme.text
                font.pixelSize: 15
                font.weight: Font.Bold
            }
            Icon { anchors.centerIn: parent; visible: pb.project === null; name: "layers"; size: 18; color: Theme.textSecondary }
        }
        Text {
            text: (Store.rev, Store.currentProjectName())
            color: Theme.text
            font.pixelSize: Theme.fsLarge
            font.weight: Font.DemiBold
            elide: Text.ElideRight
            Layout.maximumWidth: 180
        }
        Icon { name: "chevrons-up-down"; size: 16; color: Theme.textFaint }
    }
}
