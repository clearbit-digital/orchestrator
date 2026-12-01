import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// The four tabs with bottom navigation (phones) or a navigation rail (tablets, landscape).
Item {
    id: shell
    readonly property var tabs: [
        { key: "inbox", label: "Inbox", icon: "inbox" },
        { key: "agents", label: "Agents", icon: "bot" },
        { key: "comms", label: "Comms", icon: "messages" },
        { key: "more", label: "More", icon: "layout-grid" }
    ]
    function badge(key) {
        switch (key) {
        case "inbox": return Store.attentionItems(Store.rev).length
        case "agents": { Store.rev; let n = 0; for (const a of Store.agents) if (Store.inProject(a)) n += a.unreadCount; return n }
        case "comms": return Store.commsItems("open", Store.rev).length
        default: return 0
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // navigation rail
        Rectangle {
            visible: Nav.wide
            Layout.fillHeight: true
            Layout.preferredWidth: Theme.railWidth
            color: Theme.bgBar
            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: Theme.s3
                anchors.bottomMargin: Theme.s4 + Nav.safeBottom
                spacing: Theme.s3
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.bottomMargin: Theme.s4
                    implicitWidth: 56; implicitHeight: 56; radius: 16
                    color: Theme.accent
                    Icon { anchors.centerIn: parent; name: "plus"; size: 24; color: Theme.accentText }
                    Pressable { anchors.fill: parent; radius: 16; stateColor: "#26000000"; onClicked: Nav.openSheet("new") }
                    Accessible.role: Accessible.Button
                    Accessible.name: "New agent"
                }
                Repeater {
                    model: shell.tabs
                    NavItem {
                        required property var modelData
                        Layout.alignment: Qt.AlignHCenter
                        tab: modelData
                        badge: shell.badge(modelData.key)
                    }
                }
                Item { Layout.fillHeight: true }
            }
            Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.border }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Repeater {
                    model: shell.tabs
                    // each tab is created the first time it's shown, then kept for its state
                    Loader {
                        required property var modelData
                        readonly property bool current: Nav.tab === modelData.key
                        property bool used: false
                        anchors.fill: parent
                        visible: current
                        active: current || used
                        onLoaded: used = true
                        sourceComponent: {
                            switch (modelData.key) {
                            case "inbox": return inboxPage
                            case "agents": return agentsPage
                            case "comms": return commsPage
                            default: return morePage
                            }
                        }
                    }
                }
            }

            // bottom navigation (hidden while typing, like most Android apps)
            Rectangle {
                visible: !Nav.wide && !Qt.inputMethod.visible
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.navHeight + Nav.safeBottom
                color: Theme.bgBar
                Rectangle { width: parent.width; height: 1; color: Theme.border }
                RowLayout {
                    width: parent.width
                    height: Theme.navHeight
                    spacing: 0
                    Repeater {
                        model: shell.tabs
                        NavItem {
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            tab: modelData
                            badge: shell.badge(modelData.key)
                        }
                    }
                }
            }
        }
    }

    Component { id: inboxPage; InboxPage {} }
    Component { id: agentsPage; AgentsPage {} }
    Component { id: commsPage; CommsPage {} }
    Component { id: morePage; MorePage {} }
}
