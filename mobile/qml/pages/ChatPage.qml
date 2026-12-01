import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// One agent: header, transcript, requests waiting on you, composer.
Item {
    id: chat
    property string agentId
    property bool embedded: false          // detail pane of a wide layout: no back button
    readonly property var agent: (Store.rev, Store.agent(agentId))
    readonly property string status: (Store.rev, agent ? agent.status : "")
    // inbox items that aren't already inline in the transcript
    readonly property var pending: Store.attentionFor(agentId, Store.rev).filter(i => i.type === "question" || i.type === "spawn")
    property bool atBottom: true

    // the server's conversation (fetched on first look, then kept up to date), or the sample one
    readonly property var transcript: Store.live ? (agent ? agent.transcript : null) : tx

    function load() {
        if (!Store.live) {
            tx.clear()
            for (const it of Mock.transcript(agentId)) tx.append(it)
        }
        Store.markRead(agentId)
        atBottom = true
        Qt.callLater(() => list.positionViewAtEnd())
    }
    onAgentIdChanged: load()
    Component.onCompleted: load()
    // read while it's open (the server counts what arrives while nobody looks)
    Connections {
        target: Store.live && chat.agent ? chat.agent : null
        function onUnreadCountChanged() { if (chat.visible && chat.agent.unreadCount > 0) Qt.callLater(() => Store.markRead(chat.agentId)) }
    }

    // demo mode: the sample transcript, following Mock's changes
    ListModel { id: tx }
    Connections {
        target: Store.live ? null : Mock
        function onItemAppended(id, item) {
            if (id !== chat.agentId) return
            const follow = chat.atBottom
            tx.append(item)
            if (follow) Qt.callLater(() => list.positionViewAtEnd())
        }
        function onItemChanged(id, requestId, state) {
            if (id !== chat.agentId) return
            if (requestId === "stream") {
                const items = Mock.transcript(id)
                for (let i = 0; i < tx.count && i < items.length; ++i)
                    if (tx.get(i).streaming !== items[i].streaming || tx.get(i).text !== items[i].text) tx.set(i, items[i])
                if (chat.atBottom) Qt.callLater(() => list.positionViewAtEnd())
                return
            }
            for (let i = 0; i < tx.count; ++i)
                if (tx.get(i).requestId === requestId) tx.setProperty(i, "permissionState", state)
        }
    }

    Rectangle { anchors.fill: parent; color: Theme.bg }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        TopBar {
            Layout.fillWidth: true
            back: !chat.embedded
            divider: !list.atYBeginning
            onBackClicked: Nav.back()
            titleItem: Component {
                Item {
                    implicitHeight: 48
                    Pressable { anchors.fill: parent; radius: 12; onClicked: Nav.openSheet("details", { agentId: chat.agentId }) }
                    RowLayout {
                        anchors.fill: parent
                        spacing: Theme.s3
                        Avatar { agent: chat.agent; status: chat.status; size: 38 }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1
                            NameLine {
                                Layout.fillWidth: true
                                text: chat.agent ? chat.agent.name : ""
                                pixelSize: Theme.fsLarge
                                Badge {
                                    text: chat.agent ? Theme.engineShort(chat.agent.engine) : ""
                                    tint: Theme.engineColor(chat.agent ? chat.agent.engine : "")
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: chat.agent ? (Store.rev, chat.agent.statusText) : ""
                                color: chat.status === "waiting" ? Theme.warning : chat.status === "busy" ? Theme.busy : Theme.textMuted
                                font.pixelSize: Theme.fsSmall
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }
            IconButton {
                visible: chat.status === "busy"
                icon: "circle-stop"
                color: Theme.danger
                label: "Interrupt"
                onClicked: { Store.interrupt(chat.agentId); Nav.snack("Interrupted " + chat.agent.name) }
            }
            IconButton {
                visible: chat.status === "stopped"
                icon: "play"
                color: Theme.success
                label: "Resume"
                onClicked: { Store.resumeAgent(chat.agentId); Nav.snack("Resuming " + chat.agent.name) }
            }
            IconButton {
                visible: chat.agent && (chat.agent.role === "orchestrator" || chat.agent.role === "goal")
                icon: "users"
                label: "Team"
                badge: Store.children(chat.agentId, Store.rev).length
                badgeColor: Theme.borderStrong
                badgeTextColor: Theme.text
                onClicked: Nav.openSheet("team", { agentId: chat.agentId })
            }
            IconButton {
                icon: "more"
                label: "More"
                onClicked: Nav.openSheet("menu", { agentId: chat.agentId, fromChat: true })
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            ListView {
                id: list
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width, Theme.contentMax)
                model: chat.transcript
                topMargin: Theme.s2
                bottomMargin: Theme.s3
                boundsBehavior: Theme.flickBounds
                cacheBuffer: 1600
                reuseItems: true
                synchronousDrag: true
                flickDeceleration: Theme.flickDeceleration
                maximumFlickVelocity: Theme.maximumFlickVelocity
                // follow new content unless you scrolled up to read
                onAtYEndChanged: if (moving) chat.atBottom = atYEnd
                onMovementEnded: chat.atBottom = atYEnd
                onContentHeightChanged: if (chat.atBottom) Qt.callLater(positionViewAtEnd)
                onHeightChanged: if (chat.atBottom) Qt.callLater(positionViewAtEnd)
                delegate: TxDelegate { agent: chat.agent }
                footer: Column {
                    width: ListView.view.width
                    spacing: Theme.s3
                    topPadding: chat.pending.length > 0 ? Theme.s2 : 0
                    Repeater {
                        model: chat.pending
                        AttentionCard {
                            required property var modelData
                            x: Theme.s4
                            width: parent.width - 2 * Theme.s4
                            item: modelData
                        }
                    }
                }
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded; width: 4 }
            }

            // jump to the latest message
            Rectangle {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: Theme.s4
                width: 44; height: 44; radius: 22
                color: Theme.surfaceActive
                border.width: 1
                border.color: Theme.borderStrong
                opacity: chat.atBottom ? 0 : 1
                visible: opacity > 0
                Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
                Icon { anchors.centerIn: parent; name: "arrow-down"; size: 20; color: Theme.text }
                Pressable { anchors.fill: parent; radius: 22; onClicked: { chat.atBottom = true; list.positionViewAtEnd() } }
            }
        }

        Composer {
            id: composer
            Layout.fillWidth: true
            agent: chat.agent
            onSent: Qt.callLater(() => list.positionViewAtEnd())
        }
    }
}
