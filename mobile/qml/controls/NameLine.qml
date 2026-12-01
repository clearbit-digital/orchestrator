import QtQuick
import OrchestratorMobile

// "name [badges]            trailing" on one line: the name elides only when it really doesn't fit,
// badges stay next to it, the trailing text stays right-aligned.
Item {
    id: nl
    property string text
    property color color: Theme.text
    property int pixelSize: Theme.fsBody
    property int weight: Font.DemiBold
    property string trailing
    default property alias badges: badgeRow.data

    implicitHeight: name.implicitHeight
    implicitWidth: name.implicitWidth + badgeRow.width + trail.implicitWidth + 16

    Text {
        id: name
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(implicitWidth, nl.width - (badgeRow.width > 0 ? badgeRow.width + 6 : 0) - (trail.text !== "" ? trail.implicitWidth + 8 : 0))
        text: nl.text
        color: nl.color
        font.pixelSize: nl.pixelSize
        font.weight: nl.weight
        elide: Text.ElideRight
    }
    Row {
        id: badgeRow
        x: name.width + 6
        anchors.verticalCenter: parent.verticalCenter
        spacing: 6
    }
    Text {
        id: trail
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        text: nl.trailing
        color: Theme.textFaint
        font.pixelSize: Theme.fsCaption
    }
}
