pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Empty state for the Backlogs page: a small illustrated queue and how backlogs work.
Flickable {
    id: intro
    property bool hasExperts: false
    signal newRequested()
    signal expertsRequested()

    clip: true
    contentHeight: col.implicitHeight + 64
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    ColumnLayout {
        id: col
        width: Math.min(600, intro.width - 64)
        x: (intro.width - width) / 2
        y: Math.max(32, (intro.height - implicitHeight) / 2 - 20)
        spacing: 0

        // illustration: a tiny queue
        Rectangle {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: 340
            implicitHeight: demoCol.implicitHeight + 16
            radius: Theme.r4
            color: Theme.surface
            border.color: Theme.border
            Shadow { radius: Theme.r4; layers: 4; strength: 0.05; offsetY: 4 }
            Column {
                id: demoCol
                x: 8
                y: 8
                width: parent.width - 16
                spacing: 2
                Repeater {
                    model: [
                        { s: "done", t: "Mossy boulder" },
                        { s: "done", t: "Wooden signpost" },
                        { s: "running", t: "Campfire with logs" },
                        { s: "todo", t: "Broken cart wheel" }
                    ]
                    delegate: Rectangle {
                        id: demoRow
                        required property var modelData
                        required property int index
                        width: demoCol.width
                        height: 32
                        radius: Theme.r2
                        color: modelData.s === "running" ? Theme.alpha(Theme.busy, 0.06) : "transparent"
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 8
                            Text {
                                text: demoRow.index + 1
                                color: Theme.textFaint
                                font.pixelSize: 11
                                font.family: Theme.fontMono
                            }
                            BacklogStatusPill { status: demoRow.modelData.s; Layout.preferredWidth: 78 }
                            Text {
                                Layout.fillWidth: true
                                text: demoRow.modelData.t
                                color: demoRow.modelData.s === "done" ? Theme.textSecondary : Theme.text
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                            Icon {
                                visible: demoRow.modelData.s !== "todo"
                                name: "bot"
                                size: 12
                                color: Theme.textFaint
                            }
                        }
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 22
            horizontalAlignment: Text.AlignHCenter
            text: "Queue it up, let an expert work through it"
            color: Theme.text
            font.pixelSize: 20
            font.weight: Font.DemiBold
            font.letterSpacing: -0.3
        }
        Text {
            Layout.fillWidth: true
            Layout.topMargin: 8
            horizontalAlignment: Text.AlignHCenter
            text: "A backlog is a typed list of similar work for one project — 3D models to build, textures to enhance, endpoints to test. Each item goes to the same expert, so results stay consistent."
            color: Theme.textMuted
            font.pixelSize: 13
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.topMargin: 22
            implicitHeight: steps.implicitHeight
            radius: Theme.r4
            color: Theme.surface
            border.color: Theme.border
            Column {
                id: steps
                width: parent.width
                Repeater {
                    model: [
                        { n: "1", tint: "#e879c6", title: "Pick an expert",
                          body: "Preprompt and skills for this kind of work. Build one with AI in a minute." },
                        { n: "2", tint: Theme.orch, title: "Fill the queue",
                          body: "Type items, paste details, let an AI planner propose them from the project, or let an orchestrator add them." },
                        { n: "3", tint: Theme.busy, title: "Start",
                          body: "A fresh agent per item (up to 8 in parallel) or one long-lived agent. Results, retries and agents per item." }
                    ]
                    delegate: Item {
                        id: st
                        required property var modelData
                        required property int index
                        width: steps.width
                        height: stRow.implicitHeight + 24
                        Rectangle {
                            visible: st.index > 0
                            x: 14
                            width: parent.width - 28
                            height: 1
                            color: Theme.borderSoft
                        }
                        RowLayout {
                            id: stRow
                            x: 14
                            y: 12
                            width: parent.width - 28
                            spacing: 12
                            Rectangle {
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 24
                                Layout.preferredHeight: 24
                                radius: Theme.rad(12)
                                color: Theme.alpha(st.modelData.tint, 0.14)
                                border.color: Theme.alpha(st.modelData.tint, 0.3)
                                Text {
                                    anchors.centerIn: parent
                                    text: st.modelData.n
                                    color: st.modelData.tint
                                    font.pixelSize: 11
                                    font.weight: Font.Bold
                                }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text { text: st.modelData.title; color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                                Text {
                                    Layout.fillWidth: true
                                    text: st.modelData.body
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
                iconName: "plus"
                text: "New backlog"
                onClicked: intro.newRequested()
            }
            Btn {
                iconName: "graduation-cap"
                text: intro.hasExperts ? "Manage experts" : "Create an expert first"
                onClicked: intro.expertsRequested()
            }
        }
    }
}
