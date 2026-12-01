pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// Library row for an expert: icon, name, description, skill chips.
//   ExpertCard { expert: modelData; active: page.selectedId === modelData.id; onClicked: page.select(modelData.id) }
MouseArea {
    id: card
    property var expert: ({})            // App.workspace.experts entry (or a draft {name, description, skills})
    property bool active: false
    property bool dirty: false
    property bool draft: false
    readonly property var skills: expert && expert.skills ? expert.skills : []
    readonly property color tint: "#e879c6"          // experts accent

    implicitHeight: col.implicitHeight + 22
    hoverEnabled: true
    cursorShape: Qt.PointingHandCursor

    Rectangle {
        x: 8
        width: parent.width - 16
        height: parent.height - 4
        y: 2
        radius: Theme.r3
        color: card.active ? Theme.selected : card.containsMouse ? Theme.hover : "transparent"
        border.color: card.active ? Theme.borderStrong : "transparent"
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }

    RowLayout {
        id: col
        x: 18
        y: 11
        width: parent.width - 34
        spacing: 10

        Item {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: 28
            Layout.preferredHeight: 28
            Rectangle {
                anchors.fill: parent
                radius: Theme.rad(8)
                color: Theme.alpha(card.tint, 0.14)
                border.color: Theme.alpha(card.tint, 0.3)
                Icon { anchors.centerIn: parent; name: card.draft ? "pencil" : "graduation-cap"; size: 13; color: card.tint }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Text {
                    Layout.fillWidth: true
                    text: card.expert.name || "Untitled expert"
                    color: card.active ? Theme.text : Theme.textSecondary
                    font.pixelSize: 13
                    font.weight: card.active ? Font.DemiBold : Font.Medium
                    elide: Text.ElideRight
                }
                Rectangle {
                    visible: card.dirty
                    Layout.preferredWidth: 6
                    Layout.preferredHeight: 6
                    radius: Theme.rad(3)
                    color: Theme.warning
                }
            }
            Text {
                Layout.fillWidth: true
                text: card.draft ? "Draft · not saved yet" : (card.expert.description || "No description")
                color: Theme.textFaint
                font.pixelSize: 12
                elide: Text.ElideRight
            }
            Row {
                Layout.fillWidth: true
                Layout.topMargin: 3
                spacing: 4
                clip: true
                Rectangle {
                    id: skillChip
                    readonly property real maxW: card.width - 72 - (card.skills.length > 1 ? 30 : 0)
                    visible: card.skills.length > 0 && maxW > 50
                    height: 18
                    width: Math.min(skillText.implicitWidth + 25, maxW)
                    radius: Theme.rad(5)
                    color: Theme.alpha(card.tint, 0.08)
                    border.color: Theme.alpha(card.tint, 0.2)
                    Icon { x: 5; anchors.verticalCenter: parent.verticalCenter; name: "puzzle"; size: 10; color: card.tint }
                    Text {
                        id: skillText
                        x: 19
                        width: skillChip.width - 25
                        anchors.verticalCenter: parent.verticalCenter
                        text: card.skills.length > 0 ? card.skills[0] : ""
                        color: Theme.textSecondary
                        font.pixelSize: 10
                        font.family: Theme.fontMono
                        elide: Text.ElideRight
                    }
                }
                Badge {
                    visible: card.skills.length > 1
                    text: "+" + (card.skills.length - 1)
                    tint: Theme.textFaint
                }
            }
        }
    }
}
