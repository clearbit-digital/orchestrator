import QtQuick
import QtQuick.Layouts
import Orchestrator

Rectangle {
    id: v
    property var agent: null
    color: Theme.paneBg

    function focusComposer() { composer.focusInput() }
    function openBtw() { header.openBtw() }
    function openFind() { if (v.tx) findBar.open() }
    function jumpToPrevUser() { if (v.tx) v.tx.jumpToPreviousUser() }
    // Search all chats opened this agent at a row; its transcript may still be laying out, so wait a beat.
    Connections {
        target: Store
        function onJumpToRowRequested(agentId, row) { v.jumpAgent = agentId; v.jumpRow = row; jumpTimer.restart() }
    }
    property string jumpAgent: ""
    property int jumpRow: -1
    Timer {
        id: jumpTimer
        interval: 120
        onTriggered: if (v.tx && v.agent && v.agent.id === v.jumpAgent) v.tx.showRow(v.jumpRow)
    }
    function clearMatches() { if (v.tx) v.tx.clearMatches() }

    // The transcripts of the last few agents stay alive (hidden), so switching back to one is instant
    // instead of rebuilding every message.
    readonly property int cachedViews: 6
    property var _views: ({})        // agent id -> TranscriptView
    property var _recent: []         // agent ids, most recently shown first
    property TranscriptView tx: null

    onAgentChanged: { showTranscript(); prewarm.restart() }
    Component.onCompleted: showTranscript()

    function showTranscript() {
        let view = null
        if (agent) {
            view = _views[agent.id] || null
            if (!view) {
                view = txComp.createObject(txHost, { agent: agent })
                _views[agent.id] = view
            }
            _recent = [agent.id].concat(_recent.filter(id => id !== agent.id))
            while (_recent.length > cachedViews) dropView(_recent.pop())
        }
        if (tx && tx !== view) tx.visible = false
        if (view) view.visible = true
        tx = view
    }
    // Once the shown chat has settled, build the transcripts of its neighbours in the sidebar (hidden, one per
    // tick) so that moving up or down the list finds them ready. Never evicts a chat that was really opened.
    Timer {
        id: prewarm
        interval: 350
        onTriggered: {
            if (!v.agent || !v.visible || v._recent.length >= v.cachedViews) return
            const list = Store.visibleAgents
            const at = list.indexOf(v.agent)
            if (at < 0) return
            for (let d = 1; d < list.length; ++d) {
                for (const i of [at + d, at - d]) {
                    const a = i >= 0 && i < list.length ? list[i] : null
                    if (!a || v._views[a.id]) continue
                    v._views[a.id] = txComp.createObject(txHost, { agent: a, visible: false })
                    v._recent = v._recent.concat([a.id])
                    prewarm.restart()
                    return
                }
            }
        }
    }
    function dropView(id) {
        const view = _views[id]
        delete _views[id]
        if (view) view.destroy()
    }
    Connections {
        target: App.agents
        function onCountChanged() {
            for (const id of Object.keys(v._views)) {
                if (App.agentById(id)) continue
                v.dropView(id)
                v._recent = v._recent.filter(x => x !== id)
            }
        }
    }
    Component {
        id: txComp
        TranscriptView { anchors.fill: parent; z: -1 }   // below the overlays in txHost
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        AgentHeader {
            id: header
            Layout.fillWidth: true
            agent: v.agent
        }

        Item {
            id: txHost
            Layout.fillWidth: true
            Layout.fillHeight: true
            readonly property int count: v.tx ? v.tx.count : 0

            // find in the conversation (Ctrl+F)
            FindBar {
                id: findBar
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: 12
                width: 380
                visible: false
                z: 3
                view: v.tx
                onClosed: v.clearMatches()
            }

            // helper: chat-assistant welcome with suggestions
            Column {
                id: helperWelcome
                visible: txHost.count === 0 && v.agent !== null && v.agent.role === "helper"
                anchors.centerIn: parent
                width: Math.min(560, parent.width - 64)
                spacing: 14
                readonly property var suggestions: [
                    { icon: "workflow", text: "Build a workflow for how my team should split and review work" },
                    { icon: "layers", text: "Set up model tiers and favourite models for my engines" },
                    { icon: "book-open", text: "Write project context for the current project" },
                    { icon: "network", text: "How do orchestrators and workers talk to each other?" },
                    { icon: "hand", text: "How do I take over a session running in my terminal?" }
                ]
                EngineMark {
                    anchors.horizontalCenter: parent.horizontalCenter
                    role: "helper"
                    size: 48
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "How can I help?"
                    color: Theme.text
                    font.pixelSize: 20
                    font.weight: Font.DemiBold
                }
                Text {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    text: "I know every part of Orchestrator. Ask how something works, or ask me to set up workflows, experts, backlogs, products, project context or model tiers for you."
                    color: Theme.textMuted
                    font.pixelSize: 13
                    wrapMode: Text.Wrap
                    lineHeight: 1.3
                }
                Item { width: 1; height: 4 }
                Repeater {
                    model: helperWelcome.suggestions
                    delegate: Rectangle {
                        id: sug
                        required property var modelData
                        width: helperWelcome.width
                        height: 40
                        radius: Theme.r4
                        color: sugMa.containsMouse ? Theme.surfaceHover : Theme.surface
                        border.color: sugMa.containsMouse ? Theme.borderStrong : Theme.border
                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                        MouseArea {
                            id: sugMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: v.agent.send(sug.modelData.text)
                        }
                        Row {
                            anchors.left: parent.left
                            anchors.leftMargin: 14
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 10
                            Icon { name: sug.modelData.icon; size: 15; color: Theme.accent; anchors.verticalCenter: parent.verticalCenter }
                            Text {
                                text: sug.modelData.text
                                color: Theme.textSecondary
                                font.pixelSize: 13
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                        Icon {
                            anchors.right: parent.right
                            anchors.rightMargin: 12
                            anchors.verticalCenter: parent.verticalCenter
                            name: "arrow-right"
                            size: 14
                            color: sugMa.containsMouse ? Theme.text : Theme.textFaint
                        }
                    }
                }
            }

            // empty transcript
            Column {
                visible: txHost.count === 0 && v.agent !== null && v.agent.role !== "helper"
                anchors.centerIn: parent
                spacing: 10
                EngineMark {
                    anchors.horizontalCenter: parent.horizontalCenter
                    engine: v.agent ? v.agent.engine : "claude"
                    role: v.agent ? v.agent.role : ""
                    size: 44
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(implicitWidth, v.width - 64)
                    horizontalAlignment: Text.AlignHCenter
                    text: !v.agent ? "" : v.agent.status === "queued" ? "Queued" : v.agent.busy ? "Starting " + v.agent.name + "…" : "No messages yet"
                    color: Theme.textSecondary
                    font.pixelSize: 14
                    font.weight: Font.Medium
                    elide: Text.ElideMiddle
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: v.agent && v.agent.status === "queued" ? "It starts on this task, in a fresh session:" : "Send a message below to give it a task."
                    color: Theme.textFaint
                    font.pixelSize: 13
                }
                // a queued agent's task
                Rectangle {
                    visible: v.agent !== null && v.agent.status === "queued" && v.agent.task !== ""
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: Math.min(560, v.width - 64)
                    height: taskText.implicitHeight + 24
                    radius: Theme.r4
                    color: Theme.surface
                    border.color: Theme.border
                    Text {
                        id: taskText
                        x: 12
                        y: 12
                        width: parent.width - 24
                        text: v.agent ? v.agent.task : ""
                        color: Theme.text
                        font.pixelSize: 13
                        wrapMode: Text.Wrap
                        elide: Text.ElideRight
                        maximumLineCount: 11
                    }
                }
            }

            // fade into composer
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 18
                gradient: Gradient {
                    GradientStop { position: 0; color: Theme.alpha(Theme.paneBg, 0) }
                    GradientStop { position: 1; color: Theme.paneBg }
                }
            }

            // jump to latest
            Rectangle {
                id: pill
                readonly property bool shown: v.tx !== null && !v.tx.stick && v.tx.count > 0
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: shown ? 14 : -40
                opacity: shown ? 1 : 0
                Behavior on anchors.bottomMargin { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
                Behavior on opacity { NumberAnimation { duration: Theme.dur } }
                width: pillRow.implicitWidth + 24
                height: 30
                radius: Theme.rad(15)
                color: pillMa.containsMouse ? "#2a2c35" : Theme.surfaceRaised
                border.color: Theme.borderStrong
                Shadow { radius: Theme.rad(15); layers: 4; strength: 0.1; offsetY: 3; step: 2 }
                Row {
                    id: pillRow
                    anchors.centerIn: parent
                    spacing: 6
                    Icon { name: "arrow-down"; size: 13; color: Theme.text; anchors.verticalCenter: parent.verticalCenter }
                    Text {
                        text: v.agent && v.agent.busy ? "Jump to latest · live" : "Jump to latest"
                        color: Theme.text
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                MouseArea {
                    id: pillMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: v.tx.jumpToLatest()
                }
            }
        }

        // Worker proposals waiting for the user (orchestrators, and smart-dispatch
        // proposals from any agent), right above where the user types.
        Item {
            // not spawnPanel.visible: that is the effective visibility, which stays false while this wrapper is hidden
            readonly property bool shown: !spawnPanel.autoHide || spawnPanel.pendingCount > 0
            Layout.fillWidth: true
            Layout.preferredHeight: shown ? spawnPanel.implicitHeight + 10 : 0
            visible: shown
            SpawnConfirmPanel {
                id: spawnPanel
                x: v.tx ? v.tx.columnX : 0
                y: 6
                width: v.tx ? v.tx.columnWidth : parent.width
                orchestratorId: v.agent ? v.agent.id : ""
                autoHide: true
                maxListHeight: Math.max(160, v.height * 0.35)
            }
        }

        Composer {
            id: composer
            Layout.fillWidth: true
            agent: v.agent
            columnWidth: v.tx ? v.tx.columnWidth : width
            columnX: v.tx ? v.tx.columnX : 0
        }
    }
}
