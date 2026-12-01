pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Empty state for the Goals page: the plan → work → continue loop and example objectives.
Flickable {
    id: intro
    property color tint: "#38bdf8"
    signal newRequested()
    signal exampleRequested(string objective)

    clip: true
    contentHeight: col.implicitHeight + 64
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    ColumnLayout {
        id: col
        width: Math.min(620, intro.width - 64)
        x: (intro.width - width) / 2
        y: Math.max(32, (intro.height - implicitHeight) / 2 - 20)
        spacing: 0

        // the loop
        Row {
            Layout.alignment: Qt.AlignHCenter
            spacing: 8
            Repeater {
                model: [
                    { icon: "target", label: "Objective", c: intro.tint },
                    { icon: "list-checks", label: "Plans todos", c: Theme.orch },
                    { icon: "bot", label: "Works a turn", c: Theme.cc },
                    { icon: "refresh", label: "Continues", c: Theme.busy },
                    { icon: "flag", label: "Done", c: Theme.success }
                ]
                delegate: Row {
                    id: stepItem
                    required property var modelData
                    required property int index
                    spacing: 8
                    Icon {
                        visible: stepItem.index > 0
                        name: "chevron-right"
                        size: 14
                        color: Theme.textDisabled
                        anchors.verticalCenter: parent.verticalCenter
                    }
                    Column {
                        spacing: 6
                        Rectangle {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 40
                            height: 40
                            radius: Theme.rad(11)
                            color: Theme.alpha(stepItem.modelData.c, 0.13)
                            border.color: Theme.alpha(stepItem.modelData.c, 0.32)
                            Icon { anchors.centerIn: parent; name: stepItem.modelData.icon; size: 18; color: stepItem.modelData.c }
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: stepItem.modelData.label
                            color: Theme.textMuted
                            font.pixelSize: 11
                        }
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 20
            horizontalAlignment: Text.AlignHCenter
            text: "Give an agent a goal, not a prompt"
            color: Theme.text
            font.pixelSize: 20
            font.weight: Font.DemiBold
            font.letterSpacing: -0.3
        }
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 8
            horizontalAlignment: Text.AlignHCenter
            text: "A goal is one long-running objective. The agent breaks it into todos, and after every turn the app pushes it on to the next open one — until it calls the goal complete, pauses itself, stalls for 3 turns without progress, or reaches the turn cap."
            color: Theme.textMuted
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }

        Btn {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 22
            variant: "primary"
            iconName: "target"
            text: "New goal"
            onClicked: intro.newRequested()
        }
        Text {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 18
            text: "or start from an example"
            color: Theme.textFaint
            font.pixelSize: 12
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            spacing: 6
            Repeater {
                model: [
                    "Make the map layout more realistic: rivers follow terrain, villages near water, roads along the easiest slopes",
                    "Get the test suite from 61% to 85% line coverage without slowing it down",
                    "Migrate the web client to strict TypeScript without changing behaviour"
                ]
                delegate: MouseArea {
                    id: ex
                    required property string modelData
                    Layout.fillWidth: true
                    implicitHeight: 40
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: intro.exampleRequested(ex.modelData)
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.r3
                        color: ex.containsMouse ? Theme.surfaceHover : Theme.surface
                        border.color: ex.containsMouse ? Theme.borderStrong : Theme.border
                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 10
                        Icon { name: "target"; size: 13; color: ex.containsMouse ? intro.tint : Theme.textFaint }
                        Text {
                            Layout.fillWidth: true
                            text: ex.modelData
                            color: ex.containsMouse ? Theme.text : Theme.textSecondary
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        Icon { name: "arrow-right"; size: 13; color: ex.containsMouse ? Theme.textMuted : Theme.textDisabled }
                    }
                }
            }
        }
    }
}
