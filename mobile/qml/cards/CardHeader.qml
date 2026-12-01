import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// "<avatar> name · what they want · time" — tap to open the agent.
Item {
    id: h
    property var agent: null
    property string action
    property color actionColor: Theme.textMuted
    property date when: new Date()
    property bool tappable: true

    Layout.fillWidth: true
    implicitHeight: 52

    Pressable {
        anchors.fill: parent
        anchors.margins: -4
        radius: 12
        enabled: h.tappable && h.agent !== null
        onClicked: Nav.openAgent(h.agent.id)
    }
    RowLayout {
        anchors.fill: parent
        spacing: Theme.s3
        Avatar { agent: h.agent; size: 36; showStatus: false }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 1
            Text {
                Layout.fillWidth: true
                text: h.agent ? h.agent.name : ""
                color: Theme.text
                font.pixelSize: Theme.fsLabel
                font.weight: Font.DemiBold
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                text: h.action
                color: h.actionColor
                font.pixelSize: Theme.fsSmall
                elide: Text.ElideRight
            }
        }
        Text {
            text: Fmt.ago(h.when)
            color: Theme.textFaint
            font.pixelSize: Theme.fsCaption
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 8
        }
    }
}
