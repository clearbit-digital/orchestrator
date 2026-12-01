pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Empty state for the Screenshots page: agents add screenshots on their own; how and where.
Flickable {
    id: intro
    property string folder: ""
    signal askRequested()
    signal openFolderRequested()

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

        // illustration: a fanned stack of frames
        Item {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 180
            Layout.preferredHeight: 110
            Repeater {
                model: [
                    { r: -9, x: 18, y: 14, c: Theme.cc },
                    { r: 7, x: 52, y: 10, c: Theme.cmd },
                    { r: 0, x: 34, y: 4, c: Theme.info }
                ]
                delegate: Rectangle {
                    id: fr
                    required property var modelData
                    required property int index
                    x: modelData.x
                    y: modelData.y
                    width: 116
                    height: 84
                    rotation: modelData.r
                    radius: Theme.rad(10)
                    color: Theme.surfaceRaised
                    border.color: fr.index === 2 ? Theme.alpha(Theme.info, 0.45) : Theme.borderStrong
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 6
                        radius: Theme.rad(6)
                        gradient: Gradient {
                            GradientStop { position: 0; color: Theme.alpha(fr.modelData.c, 0.28) }
                            GradientStop { position: 1; color: Theme.alpha(fr.modelData.c, 0.06) }
                        }
                        Icon {
                            visible: fr.index === 2
                            anchors.centerIn: parent
                            name: "camera"
                            size: 22
                            color: Theme.info
                        }
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 18
            horizontalAlignment: Text.AlignHCenter
            text: "Screenshots you ask for land here"
            color: Theme.text
            font.pixelSize: 20
            font.weight: Font.DemiBold
            font.letterSpacing: -0.3
        }
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 8
            horizontalAlignment: Text.AlignHCenter
            text: "Agents don't screenshot on their own. Ask one to capture a screen, a state, or a render, and it lands here with a caption. Nothing to set up."
            color: Theme.textMuted
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.topMargin: 22
            columns: col.width > 540 ? 3 : 1
            columnSpacing: 10
            rowSpacing: 10
            Repeater {
                model: [
                    { icon: "bot", tint: Theme.cc, title: "Only when you ask",
                      body: "Agents have save_screenshot and capture_screen, and use them when you ask." },
                    { icon: "folder", tint: Theme.success, title: "One folder per project",
                      body: "Managed by the app, captioned, browsable by project, agent and day." },
                    { icon: "camera", tint: Theme.info, title: "Ask for specific shots",
                      body: "Tell any agent what to capture — screens, breakpoints, states, renders." }
                ]
                delegate: Rectangle {
                    id: card
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    implicitHeight: cardCol.implicitHeight + 26
                    radius: Theme.r4
                    color: Theme.surface
                    border.color: Theme.border
                    ColumnLayout {
                        id: cardCol
                        x: 14
                        y: 13
                        width: parent.width - 28
                        spacing: 8
                        Rectangle {
                            Layout.preferredWidth: 28
                            Layout.preferredHeight: 28
                            radius: Theme.rad(8)
                            color: Theme.alpha(card.modelData.tint, 0.12)
                            border.color: Theme.alpha(card.modelData.tint, 0.25)
                            Icon { anchors.centerIn: parent; name: card.modelData.icon; size: 14; color: card.modelData.tint }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.title
                            color: Theme.text
                            font.pixelSize: 13
                            font.weight: Font.DemiBold
                            wrapMode: Text.Wrap
                        }
                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.body
                            color: Theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 22
            spacing: 8
            Btn {
                variant: "primary"
                iconName: "camera"
                text: "Ask an agent for screenshots…"
                onClicked: intro.askRequested()
            }
            Btn {
                iconName: "folder-open"
                text: "Open folder"
                tipText: intro.folder
                onClicked: intro.openFolderRequested()
            }
        }
        Text {
            visible: intro.folder !== ""
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 12
            text: intro.folder
            color: Theme.textFaint
            font.pixelSize: 11
            font.family: Theme.fontMono
        }
    }
}
