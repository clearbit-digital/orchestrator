pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Empty state for the Experts page: what experts and skills are, with example ideas that
// prefill the "Build with AI" goal.
Flickable {
    id: intro
    property color tint: "#e879c6"
    signal buildRequested(string goal)
    signal newRequested()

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

        // hero: three stacked "specialist" tiles
        Item {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 132
            Layout.preferredHeight: 56
            Repeater {
                model: [
                    { x: 6, icon: "glyph-cc", c: Theme.cc, r: -10 },
                    { x: 82, icon: "glyph-cmd", c: Theme.cmd, r: 10 }
                ]
                delegate: Rectangle {
                    required property var modelData
                    x: modelData.x
                    y: 8
                    width: 44
                    height: 44
                    radius: Theme.rad(12)
                    rotation: modelData.r
                    color: Theme.alpha(modelData.c, 0.12)
                    border.color: Theme.alpha(modelData.c, 0.3)
                    Icon { anchors.centerIn: parent; name: parent.modelData.icon; size: 20; color: parent.modelData.c }
                }
            }
            Rectangle {
                x: 40
                width: 52
                height: 52
                radius: Theme.rad(14)
                gradient: Gradient {
                    orientation: Gradient.Horizontal
                    GradientStop { position: 0; color: "#d46cf0" }
                    GradientStop { position: 1; color: intro.tint }
                }
                border.color: Theme.alpha("#ffffff", 0.2)
                Icon { anchors.centerIn: parent; name: "graduation-cap"; size: 24; color: "#ffffff" }
            }
        }
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 18
            horizontalAlignment: Text.AlignHCenter
            text: "Build a bench of specialists"
            color: Theme.text
            font.pixelSize: 20
            font.weight: Font.DemiBold
            font.letterSpacing: -0.3
        }
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 8
            horizontalAlignment: Text.AlignHCenter
            text: "An expert is a reusable agent preset — a focused preprompt and skills it pulls in when needed, ready to run on any engine or model. Point a backlog at an expert and it works through the queue the same way every time."
            color: Theme.textMuted
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }

        SectionHeader {
            Layout.fillWidth: true
            Layout.topMargin: 24
            Layout.bottomMargin: 6
            text: "What makes an expert"
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: topics.implicitHeight
            radius: Theme.r4
            color: Theme.surface
            border.color: Theme.border
            Column {
                id: topics
                width: parent.width
                Repeater {
                    model: [
                        { icon: "cpu", tint: Theme.cc, title: "Any model",
                          body: "No engine or model is baked in: pick Claude Code, Command Code or Cursor and any model each time you run it, and optionally give it its own git worktree." },
                        { icon: "file-text", tint: Theme.info, title: "Preprompt",
                          body: "Who the expert is, what it produces, its conventions and its definition of done. Added to every session it runs." },
                        { icon: "puzzle", tint: intro.tint, title: "Skills",
                          body: "SKILL.md files with procedures and commands — e.g. “model a prop in Blender”, “export .glb” — loaded only when relevant." },
                        { icon: "list-todo", tint: Theme.success, title: "Put to work",
                          body: "Backlogs hand each item to the expert (a fresh agent per item, or one long-lived agent). You can also run it directly." }
                    ]
                    delegate: Item {
                        id: topic
                        required property var modelData
                        required property int index
                        width: topics.width
                        height: topicRow.implicitHeight + 24
                        Rectangle {
                            visible: topic.index > 0
                            x: 14
                            width: parent.width - 28
                            height: 1
                            color: Theme.borderSoft
                        }
                        RowLayout {
                            id: topicRow
                            x: 14
                            y: 12
                            width: parent.width - 28
                            spacing: 12
                            Rectangle {
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 28
                                Layout.preferredHeight: 28
                                radius: Theme.rad(8)
                                color: Theme.alpha(topic.modelData.tint, 0.12)
                                border.color: Theme.alpha(topic.modelData.tint, 0.25)
                                Icon { anchors.centerIn: parent; name: topic.modelData.icon; size: 14; color: topic.modelData.tint }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { text: topic.modelData.title; color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                                Text {
                                    Layout.fillWidth: true
                                    text: topic.modelData.body
                                    color: Theme.textMuted
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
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
                iconName: "sparkles"
                text: "Build with AI"
                onClicked: intro.buildRequested("")
            }
            Btn {
                iconName: "plus"
                text: "New blank expert"
                onClicked: intro.newRequested()
            }
        }
        Text {
            Layout.alignment: Qt.AlignHCenter
            Layout.topMargin: 18
            text: "or start from an idea"
            color: Theme.textFaint
            font.pixelSize: 12
        }
        GridLayout {
            Layout.fillWidth: true
            Layout.topMargin: 8
            columns: col.width > 520 ? 3 : 1
            columnSpacing: 8
            rowSpacing: 8
            Repeater {
                model: [
                    { icon: "package", title: "Low-poly prop modeller",
                      goal: "A Blender low-poly prop modeller that builds props from a short brief and exports .glb into assets/models" },
                    { icon: "image", title: "Texture enhancer",
                      goal: "A texture enhancement expert that upscales and cleans up textures in assets/textures, keeping names and formats" },
                    { icon: "check-circle", title: "Test writer",
                      goal: "A test-writing expert that adds focused unit tests for one module at a time and runs them before reporting" }
                ]
                delegate: MouseArea {
                    id: idea
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    Layout.fillHeight: true
                    implicitHeight: ideaCol.implicitHeight + 22
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: intro.buildRequested(idea.modelData.goal)
                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.r3
                        color: idea.containsMouse ? Theme.surfaceHover : Theme.surface
                        border.color: idea.containsMouse ? Theme.borderStrong : Theme.border
                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                    }
                    ColumnLayout {
                        id: ideaCol
                        x: 12
                        y: 11
                        width: parent.width - 24
                        spacing: 4
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Icon { name: idea.modelData.icon; size: 13; color: Theme.textMuted }
                            Text {
                                Layout.fillWidth: true
                                text: idea.modelData.title
                                color: Theme.textSecondary
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Icon {
                                name: "sparkles"
                                size: 12
                                color: idea.containsMouse ? Theme.orch : Theme.textDisabled
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: idea.modelData.goal
                            color: Theme.textFaint
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                            maximumLineCount: 3
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }
}
