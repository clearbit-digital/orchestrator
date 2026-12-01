import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Everything waiting on you, answerable in place: permissions, questions, plans, proposed workers,
// approvals. The phone's main job.
Item {
    id: page
    readonly property var items: Store.attentionItems(Store.rev)
    readonly property var counts: Store.counts(Store.rev)
    readonly property int elsewhere: Store.attentionElsewhere(Store.rev)
    readonly property var resumable: (Store.rev, Store.resumableNames)
    readonly property var finished: Store.finishedAgents(Store.rev)

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TopBar {
            Layout.fillWidth: true
            divider: !list.atYBeginning
            titleItem: Component { ProjectButton {} }
            Item {
                width: Theme.touch; height: Theme.touch
                Rectangle {
                    anchors.centerIn: parent
                    width: 10; height: 10; radius: 5
                    color: Store.connection.state === "connected" ? Theme.success
                         : Store.connection.state === "demo" ? Theme.textFaint : Theme.warning
                }
                Pressable { anchors.centerIn: parent; width: 40; height: 40; radius: 20; onClicked: Nav.openPage("settings") }
                Accessible.role: Accessible.Button
                Accessible.name: Store.connection.state === "connected" ? "Connected to " + Store.connection.host
                                 : Store.connection.state === "demo" ? "Sample data" : "Not connected"
            }
            IconButton { icon: "gauge"; label: "Usage"; onClicked: Nav.openSheet("usage") }
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: Theme.s3
            boundsBehavior: Theme.flickBounds
            model: page.items
            bottomMargin: Theme.s6
            cacheBuffer: 800
            reuseItems: true
            synchronousDrag: true
            flickDeceleration: Theme.flickDeceleration
            maximumFlickVelocity: Theme.maximumFlickVelocity

            readonly property real colWidth: Math.min(width, Theme.contentMax)
            readonly property real colX: (width - colWidth) / 2 + Theme.s4

            header: ColumnLayout {
                x: list.colX
                width: list.colWidth - 2 * Theme.s4
                spacing: Theme.s3

                ColumnLayout {
                    Layout.topMargin: Theme.s2
                    spacing: 2
                    Text {
                        text: page.items.length > 0 ? "Needs you" : "All clear"
                        color: Theme.text
                        font.pixelSize: Theme.fsHeadline
                        font.weight: Font.DemiBold
                    }
                    Text {
                        text: page.counts.busy + " working · " + page.counts.all + " agents · " + Fmt.money(page.counts.cost) + " today"
                        color: Theme.textMuted
                        font.pixelSize: Theme.fsLabel
                    }
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: list.colWidth > 560 ? 4 : 2
                    columnSpacing: Theme.s2
                    rowSpacing: Theme.s2
                    StatTile {
                        Layout.fillWidth: true; Layout.preferredWidth: 1
                        icon: "shield-alert"; tint: Theme.warning; label: "Needs you"; value: page.items.length
                        onClicked: { Nav.agentFilter = "waiting"; Nav.tab = "agents" }
                    }
                    StatTile {
                        Layout.fillWidth: true; Layout.preferredWidth: 1
                        icon: "activity"; tint: Theme.busy; label: "Working"; value: page.counts.busy
                        onClicked: { Nav.agentFilter = "busy"; Nav.tab = "agents" }
                    }
                    StatTile {
                        Layout.fillWidth: true; Layout.preferredWidth: 1
                        visible: list.colWidth > 560
                        icon: "check-circle"; tint: Theme.success; label: "Idle"; value: page.counts.idle
                        onClicked: { Nav.agentFilter = "idle"; Nav.tab = "agents" }
                    }
                    StatTile {
                        Layout.fillWidth: true; Layout.preferredWidth: 1
                        visible: list.colWidth > 560
                        icon: "coins"; tint: Theme.textSecondary; label: "Spend today"; value: Fmt.money(Store.usage.spendToday)
                        onClicked: Nav.openSheet("usage")
                    }
                }

                // agents that were working when the app last quit
                Card {
                    Layout.fillWidth: true
                    visible: page.resumable.length > 0
                    accentColor: Theme.accent
                    implicitHeight: resumeCol.implicitHeight + 2 * Theme.s4
                    RowLayout {
                        id: resumeCol
                        anchors.fill: parent
                        anchors.margins: Theme.s4
                        spacing: Theme.s3
                        Icon { name: "history"; size: 22; color: Theme.accent }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                text: Fmt.plural(page.resumable.length, "agent") + " from last time"
                                color: Theme.text
                                font.pixelSize: Theme.fsLabel
                                font.weight: Font.DemiBold
                            }
                            Text {
                                Layout.fillWidth: true
                                text: page.resumable.join(", ") + " — each continues in its saved session"
                                color: Theme.textMuted
                                font.pixelSize: Theme.fsSmall
                                wrapMode: Text.Wrap
                            }
                        }
                        Btn {
                            text: "Resume"
                            icon: "play"
                            compact: true
                            onClicked: { Store.resumeAll(); Nav.snack("Resuming saved sessions") }
                        }
                    }
                }

                // other projects need you
                Rectangle {
                    Layout.fillWidth: true
                    visible: page.elsewhere > 0
                    implicitHeight: 48
                    radius: Theme.r3
                    color: Theme.alpha(Theme.warning, 0.08)
                    border.width: 1
                    border.color: Theme.alpha(Theme.warning, 0.25)
                    Pressable { anchors.fill: parent; radius: parent.radius; onClicked: Nav.openSheet("project") }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s4
                        anchors.rightMargin: Theme.s3
                        spacing: Theme.s2
                        Icon { name: "layers"; size: 18; color: Theme.warning }
                        Text {
                            Layout.fillWidth: true
                            text: Fmt.plural(page.elsewhere, "request") + " waiting in other projects"
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fsSmall
                            elide: Text.ElideRight
                        }
                        Text {
                            text: "Show all"
                            color: Theme.warning
                            font.pixelSize: Theme.fsSmall
                            font.weight: Font.DemiBold
                            Pressable { anchors.fill: parent; anchors.margins: -12; showState: false; onClicked: Store.setProject("") }
                        }
                    }
                }

                SectionLabel {
                    Layout.fillWidth: true
                    visible: page.items.length > 0
                    text: "Waiting on you"
                    count: String(page.items.length)
                }
            }

            delegate: AttentionCard {
                required property var modelData
                x: list.colX
                width: list.colWidth - 2 * Theme.s4
                item: modelData
            }

            footer: ColumnLayout {
                x: list.colX
                width: list.colWidth - 2 * Theme.s4
                spacing: 0
                Item { Layout.preferredHeight: Theme.s3 }
                EmptyState {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.s6
                    Layout.bottomMargin: Theme.s6
                    visible: page.items.length === 0
                    title: "Nothing needs you"
                    body: "Permission requests, questions and plans show up here as soon as an agent asks."
                }
                SectionLabel {
                    Layout.fillWidth: true
                    visible: page.finished.length > 0
                    text: "Finished"
                    count: String(page.finished.length)
                }
                Repeater {
                    model: page.finished
                    Item {
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: 64
                        Pressable { anchors.fill: parent; anchors.leftMargin: -8; anchors.rightMargin: -8; radius: 14; onClicked: Nav.openAgent(modelData.id) }
                        RowLayout {
                            anchors.fill: parent
                            spacing: Theme.s3
                            Avatar { agent: modelData; size: 36 }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                Text { Layout.fillWidth: true; elide: Text.ElideRight; text: modelData.name; color: Theme.text; font.pixelSize: Theme.fsLabel; font.weight: Font.DemiBold }
                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.summary || modelData.title
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fsSmall
                                    elide: Text.ElideRight
                                }
                            }
                            Text { text: Fmt.ago(modelData.lastActivity); color: Theme.textFaint; font.pixelSize: Theme.fsCaption }
                        }
                    }
                }
            }
            ScrollBar.vertical: ScrollBar { width: 4 }
        }
    }
}
