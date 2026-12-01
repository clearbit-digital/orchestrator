import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Team side-channel: tasks, questions, replies between agents (and you).
Item {
    id: page
    property string filter: "all"
    // messages opened from their one-line preview (kept here: the list recycles its delegates)
    property var expandedIds: ({})
    function toggle(id) {
        const e = Object.assign({}, expandedIds)
        e[id] = !e[id]
        expandedIds = e
        follow = false
    }
    // newest at the bottom; stay on it unless you scrolled up to read
    property bool follow: true
    onFilterChanged: follow = true
    readonly property var items: Store.commsItems(filter, Store.rev)
    readonly property int openCount: Store.commsItems("open", Store.rev).length
    // whom the bottom bar writes to (picked in a sheet); the first lead until you pick
    property string picked: ""
    readonly property string recipient: {
        Store.rev
        if (picked !== "" && Store.agentByName(picked)) return picked
        const lead = Store.agents.find(a => a.role === "orchestrator" && Store.inProject(a)) || Store.agents.find(a => Store.inProject(a))
        return lead ? lead.name : ""
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        TopBar {
            Layout.fillWidth: true
            title: "Comms"
            subtitle: Fmt.plural(page.items.length, "message") + (page.openCount > 0 ? " · " + page.openCount + " open" : "")
            divider: !list.atYBeginning
        }
        Row {
            Layout.leftMargin: Theme.s4
            Layout.bottomMargin: 4
            spacing: Theme.s2
            Repeater {
                model: [{ f: "all", label: "All" }, { f: "questions", label: "Questions" }, { f: "open", label: "Open" }]
                Chip {
                    required property var modelData
                    text: modelData.label
                    count: modelData.f === "open" ? page.openCount : -1
                    tint: modelData.f === "all" ? Theme.accent : Theme.warning
                    checked: page.filter === modelData.f
                    onClicked: page.filter = modelData.f
                }
            }
        }
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: page.items
            spacing: 1
            bottomMargin: Theme.s3
            verticalLayoutDirection: ListView.TopToBottom
            boundsBehavior: Theme.flickBounds
            cacheBuffer: 800
            reuseItems: true
            synchronousDrag: true
            flickDeceleration: Theme.flickDeceleration
            maximumFlickVelocity: Theme.maximumFlickVelocity
            readonly property real colWidth: Math.min(width, Theme.contentMax)
            onAtYEndChanged: if (moving) page.follow = atYEnd
            onMovementEnded: page.follow = atYEnd
            onCountChanged: if (page.follow) Qt.callLater(positionViewAtEnd)
            onContentHeightChanged: if (page.follow) Qt.callLater(positionViewAtEnd)
            onHeightChanged: if (page.follow) Qt.callLater(positionViewAtEnd)
            Component.onCompleted: Qt.callLater(positionViewAtEnd)
            delegate: Item {
                id: msg
                required property var modelData
                readonly property var from: Store.agentByName(modelData.from)
                readonly property color tint: Theme.msgKindColor(modelData.kind)
                // one line until tapped; open questions stay open
                readonly property bool open: modelData.open || page.expandedIds[modelData.id] === true
                x: (list.width - list.colWidth) / 2
                width: list.colWidth
                implicitHeight: mcol.implicitHeight + 16

                Rectangle {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    radius: 12
                    color: msg.modelData.open ? Theme.alpha(Theme.warning, 0.06) : msg.open ? Theme.alpha("#ffffff", 0.03) : "transparent"
                    border.width: msg.modelData.open ? 1 : 0
                    border.color: Theme.alpha(Theme.warning, 0.3)
                }
                Pressable {
                    anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 8; radius: 12
                    enabled: !msg.modelData.open
                    onClicked: page.toggle(msg.modelData.id)
                }

                RowLayout {
                    id: mcol
                    x: Theme.s4
                    y: 8
                    width: parent.width - 2 * Theme.s4
                    spacing: Theme.s2
                    Avatar {
                        Layout.alignment: Qt.AlignTop
                        agent: msg.from
                        size: 26
                        showStatus: false
                        visible: msg.from !== null
                    }
                    Rectangle {
                        Layout.alignment: Qt.AlignTop
                        visible: msg.from === null
                        implicitWidth: 26; implicitHeight: 26; radius: 8
                        color: Theme.alpha(Theme.accent, 0.15)
                        Icon { anchors.centerIn: parent; name: "user"; size: 14; color: Theme.accent }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Text {
                                Layout.maximumWidth: msg.width * 0.45
                                elide: Text.ElideRight
                                text: msg.modelData.from
                                color: msg.from ? Theme.agentColor(msg.from) : Theme.accent
                                font.pixelSize: Theme.fsLabel
                                font.weight: Font.DemiBold
                            }
                            Icon { name: "arrow-right"; size: 12; color: Theme.textFaint }
                            Text {
                                Layout.fillWidth: true
                                text: msg.modelData.to
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fsLabel
                                elide: Text.ElideRight
                            }
                            Badge {
                                visible: msg.modelData.kind !== "message"
                                text: msg.modelData.open ? "Open" : Theme.msgKindLabel(msg.modelData.kind)
                                tint: msg.tint
                            }
                            Text { text: Fmt.ago(msg.modelData.when); color: Theme.textFaint; font.pixelSize: Theme.fsCaption }
                            Icon {
                                visible: !msg.modelData.open
                                name: "chevron-down"; size: 12; color: Theme.textFaint
                                rotation: msg.open ? 180 : 0
                            }
                        }
                        Text {
                            visible: !msg.open
                            Layout.fillWidth: true
                            text: Fmt.oneLine(msg.modelData.text)
                            color: Theme.textMuted
                            font.pixelSize: Theme.fsLabel
                            elide: Text.ElideRight
                        }
                        Markdown {
                            visible: msg.open
                            Layout.fillWidth: true
                            markdown: msg.modelData.text
                            basePx: Theme.fsLabel
                            color: Theme.textSecondary
                            maximumLineCount: 40
                            elide: Text.ElideRight
                        }
                        AnswerField {
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            visible: msg.modelData.open
                            placeholder: msg.modelData.to === "you" ? "Answer " + msg.modelData.from + "…" : "Answer " + msg.modelData.from + " as you…"
                            onSubmitted: (t) => {
                                const it = Store.attention.find(i => i.commsId === msg.modelData.id)
                                const undo = it ? Store.resolve(it.id, "answer", t) : null
                                Nav.snack("Answer sent to " + msg.modelData.from, undo ? "Undo" : "", undo)
                            }
                        }
                    }
                }
            }
            EmptyState {
                anchors.centerIn: parent
                width: parent.width - 64
                visible: list.count === 0
                icon: "messages"
                iconColor: Theme.textMuted
                title: page.filter === "open" ? "No open questions" : "No messages yet"
                body: "Agents' tasks, questions and replies to each other appear here."
            }
            ScrollBar.vertical: ScrollBar { width: 4 }
        }

        // message any agent
        Rectangle {
            Layout.fillWidth: true
            // the bottom navigation hides while typing, so then this bar pads for the system bar / keyboard
            implicitHeight: 64 + (Nav.wide || Qt.inputMethod.visible ? Math.max(Nav.safeBottom, Nav.keyboardInset) : 0)
            color: Theme.bgBar
            Rectangle { width: parent.width; height: 1; color: Theme.border }
            RowLayout {
                x: Theme.s2
                y: 8
                width: parent.width - 2 * Theme.s2
                spacing: 4
                Chip {
                    icon: "at-sign"
                    text: page.recipient
                    chevron: true
                    onClicked: Nav.openSheet("recipient", { value: page.recipient, onPicked: (v) => page.picked = v })
                }
                AnswerField {
                    Layout.fillWidth: true
                    placeholder: "Message " + page.recipient + "…"
                    onSubmitted: (t) => {
                        if (page.recipient === "") return
                        Store.messageAgent(page.recipient, t)
                        Qt.callLater(() => list.positionViewAtEnd())
                    }
                }
            }
        }
    }
}
