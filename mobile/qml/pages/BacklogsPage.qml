import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

SubPage {
    id: page
    title: "Backlogs"
    subtitle: Fmt.plural(Store.backlogs.length, "backlog")

    Repeater {
        model: (Store.rev, Store.backlogs)
        Card {
            id: b
            required property var modelData
            readonly property color tint: modelData.status === "running" ? Theme.busy : modelData.status === "done" ? Theme.success : Theme.warning
            Layout.fillWidth: true
            Layout.leftMargin: Theme.s4
            Layout.rightMargin: Theme.s4
            Layout.topMargin: Theme.s3
            implicitHeight: bcol.implicitHeight + 2 * Theme.s4

            ColumnLayout {
                id: bcol
                anchors.fill: parent
                anchors.margins: Theme.s4
                spacing: Theme.s3
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Icon { name: "list-checks"; size: 18; color: Theme.info }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; text: b.modelData.name; color: Theme.text; font.pixelSize: Theme.fsBody; font.weight: Font.DemiBold }
                    Badge { text: b.modelData.status; tint: b.tint }
                }
                Text {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: b.modelData.expert + " · " + Store.projectName(b.modelData.projectPath)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fsSmall
                }
                // done | running | to do segments
                Item {
                    Layout.fillWidth: true
                    implicitHeight: 8
                    Row {
                        anchors.fill: parent
                        spacing: 2
                        Repeater {
                            model: [
                                { n: b.modelData.done, c: Theme.success },
                                { n: b.modelData.running, c: Theme.busy },
                                { n: b.modelData.failed, c: Theme.danger },
                                { n: b.modelData.total - b.modelData.done - b.modelData.running - b.modelData.failed, c: Theme.surfaceActive }
                            ]
                            Rectangle {
                                required property var modelData
                                visible: modelData.n > 0
                                height: 8
                                radius: 4
                                width: Math.max(8, (parent.width - 6) * modelData.n / b.modelData.total)
                                color: modelData.c
                            }
                        }
                    }
                }
                Text {
                    text: b.modelData.done + " done · " + b.modelData.running + " running · " + (b.modelData.total - b.modelData.done - b.modelData.running) + " to do"
                          + (b.modelData.failed > 0 ? " · " + b.modelData.failed + " failed" : "")
                    color: Theme.textFaint
                    font.pixelSize: Theme.fsCaption
                }
                Rectangle {
                    Layout.fillWidth: true
                    visible: b.modelData.proposed > 0
                    implicitHeight: 44
                    radius: Theme.r3
                    color: Theme.alpha(Theme.warning, 0.08)
                    border.width: 1
                    border.color: Theme.alpha(Theme.warning, 0.25)
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s3
                        anchors.rightMargin: Theme.s2
                        Icon { name: "inbox"; size: 16; color: Theme.warning }
                        Text { elide: Text.ElideRight; Layout.fillWidth: true; text: b.modelData.proposed + " proposed by agents"; color: Theme.textSecondary; font.pixelSize: Theme.fsSmall }
                        Btn { text: "Approve all"; variant: "text"; tint: Theme.warning; compact: true
                              onClicked: { Store.approveProposed(b.modelData); Nav.snack("Approved proposed items") } }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: b.modelData.status !== "done"
                    spacing: Theme.s2
                    Item { Layout.fillWidth: true }
                    Btn {
                        visible: b.modelData.status === "running"
                        text: "Stop"; variant: "outlined"; compact: true
                        onClicked: { Store.stopBacklog(b.modelData); Nav.snack("Stopped " + b.modelData.name) }
                    }
                    Btn {
                        text: b.modelData.status === "running" ? "Pause" : "Start"
                        icon: b.modelData.status === "running" ? "pause" : "play"
                        variant: b.modelData.status === "running" ? "tonal" : "filled"
                        compact: true
                        onClicked: {
                            if (b.modelData.status === "running") Store.pauseBacklog(b.modelData)
                            else Store.startBacklog(b.modelData)
                        }
                    }
                }
            }
        }
    }
}
