import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Agents of the current project as a team tree. Split layouts show the chat beside the list.
Item {
    id: page
    readonly property var counts: Store.counts(Store.rev)
    readonly property var rows: Store.agentRows(Nav.agentFilter, Store.rev)

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Item {
            id: listPane
            Layout.fillHeight: true
            Layout.fillWidth: !Nav.split
            Layout.preferredWidth: Nav.split ? Theme.listPaneWidth : -1

            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                TopBar {
                    Layout.fillWidth: true
                    divider: !list.atYBeginning
                    titleItem: Component { ProjectButton {} }
                    IconButton { icon: "hand"; label: "Grab a terminal session"; onClicked: Nav.openPage("grab") }
                }
                Flow {
                    Layout.fillWidth: true
                    Layout.leftMargin: Theme.s4
                    Layout.rightMargin: Theme.s4
                    Layout.topMargin: Theme.s2
                    Layout.bottomMargin: Theme.s2
                    spacing: Theme.s2
                    Repeater {
                        model: [
                            { f: "all", label: "All", n: page.counts.all, tint: Theme.accent },
                            { f: "waiting", label: "Needs you", n: page.counts.waiting, tint: Theme.warning },
                            { f: "busy", label: "Working", n: page.counts.busy, tint: Theme.busy },
                            { f: "idle", label: "Idle", n: page.counts.idle, tint: Theme.success },
                            { f: "stopped", label: "Stopped", n: page.counts.stopped, tint: Theme.textMuted }
                        ]
                        Chip {
                            required property var modelData
                            text: modelData.label
                            count: modelData.n
                            tint: modelData.tint
                            checked: Nav.agentFilter === modelData.f
                            onClicked: Nav.agentFilter = modelData.f
                        }
                    }
                }
                ListView {
                    id: list
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: page.rows
                    topMargin: 4
                    bottomMargin: Nav.wide ? Theme.s4 : 96
                    boundsBehavior: Theme.flickBounds
                    cacheBuffer: 600
                    reuseItems: true
                    synchronousDrag: true
                    flickDeceleration: Theme.flickDeceleration
                    maximumFlickVelocity: Theme.maximumFlickVelocity
                    delegate: AgentRow {
                        required property var modelData
                        width: ListView.view.width
                        agent: modelData.agent
                        depth: modelData.depth
                        last: modelData.last
                        context: modelData.context
                        selected: Nav.split && Nav.selectedAgent === modelData.agent.id
                    }
                    EmptyState {
                        anchors.centerIn: parent
                        width: parent.width - 64
                        visible: list.count === 0
                        icon: Nav.agentFilter === "waiting" ? "check-circle" : "bot"
                        iconColor: Nav.agentFilter === "waiting" ? Theme.success : Theme.textMuted
                        title: Nav.agentFilter === "waiting" ? "Nobody needs you" : "No agents here"
                        body: Nav.agentFilter === "all" ? "Start one with New agent." : "No agent in this project matches the filter."
                    }
                    ScrollBar.vertical: ScrollBar { width: 4 }
                }
            }

            // extended FAB, shrinks to an icon while scrolling down
            Rectangle {
                id: fab
                visible: !Nav.wide
                readonly property bool extended: list.atYBeginning || list.verticalVelocity < 0
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: Theme.s4
                height: 56
                width: extended ? fabRow.implicitWidth + 40 : 56
                radius: 16
                color: Theme.accent
                Behavior on width { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
                clip: true
                Row {
                    id: fabRow
                    anchors.verticalCenter: parent.verticalCenter
                    x: fab.extended ? 20 : 16
                    spacing: 10
                    Icon { name: "plus"; size: 24; color: Theme.accentText; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        text: "New agent"
                        color: Theme.accentText
                        font.pixelSize: Theme.fsLabel
                        font.weight: Font.DemiBold
                        opacity: fab.extended ? 1 : 0
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Pressable { anchors.fill: parent; radius: 16; stateColor: "#26000000"; onClicked: Nav.openSheet("new") }
                Accessible.role: Accessible.Button
                Accessible.name: "New agent"
            }
        }

        Rectangle { visible: Nav.split; Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }

        Loader {
            Layout.fillWidth: true
            Layout.fillHeight: true
            active: Nav.split
            visible: Nav.split
            sourceComponent: Nav.selectedAgent !== "" ? detail : noSelection
        }
    }

    Component {
        id: detail
        ChatPage { agentId: Nav.selectedAgent; embedded: true }
    }
    Component {
        id: noSelection
        Item {
            EmptyState {
                anchors.centerIn: parent
                width: Math.min(parent.width - 64, 360)
                icon: "messages"
                iconColor: Theme.accent
                title: "Pick an agent"
                body: "Its conversation opens here."
            }
        }
    }
}
