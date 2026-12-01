import QtQuick
import QtQuick.Layouts
import Orchestrator

// One comms-feed message. Open questions are highlighted and answerable inline.
// compact: a one-line preview until clicked (state kept in the feed, so it survives scrolling).
Item {
    id: ci
    required property string msgId
    required property string fromId
    required property string fromName
    required property string toId
    required property string toName
    required property string text
    required property string kind
    required property string replyTo
    required property var model           // `state` would shadow Item.state
    readonly property string msgState: model.state
    required property var timestamp
    required property int index

    property var feedModel: null
    property var feedView: null           // CommsFeed: holds which messages are expanded
    property bool compact: false
    readonly property bool openQuestion: kind === "question" && msgState === "pending"
    readonly property bool expanded: !compact || openQuestion || (feedView !== null && feedView.expandedIds[msgId] === true)
    readonly property var fromAgent: fromId === "user" ? null : (App.agents.count, App.agentById(fromId))
    readonly property var toAgent: toId === "user" ? null : (App.agents.count, App.agentById(toId))
    readonly property string quoted: {
        if (!replyTo || !feedModel) return ""
        const q = feedModel.findById(replyTo)
        return q && q.text ? q.text : ""
    }
    readonly property color tint: Theme.msgKindColor(kind)

    width: ListView.view ? ListView.view.width : 300
    height: card.height + (compact ? 2 : 6)

    function nameColor(a, id) {
        if (id === "user") return Theme.text
        return a ? Theme.engineColor(a.engine) : Theme.textSecondary
    }

    Rectangle {
        id: card
        width: parent.width
        height: col.implicitHeight + 2 * col.y
        radius: Theme.rad(ci.compact ? Theme.r3 : Theme.r4)
        color: ci.openQuestion ? Theme.alpha(Theme.warning, 0.07)
             : hov.hovered || (ci.compact && ci.expanded) ? Theme.alpha("#ffffff", 0.025) : "transparent"
        border.color: ci.openQuestion ? Theme.alpha(Theme.warning, 0.4) : "transparent"
        HoverHandler { id: hov }
        MouseArea {
            anchors.fill: parent
            enabled: ci.compact && !ci.openQuestion
            cursorShape: Qt.PointingHandCursor
            onClicked: ci.feedView.toggle(ci.msgId)
        }

        ColumnLayout {
            id: col
            x: ci.compact ? 8 : 10
            y: ci.compact ? 6 : 10
            width: parent.width - 2 * x
            spacing: ci.compact ? 3 : 5

            RowLayout {
                Layout.fillWidth: true
                spacing: 5
                Icon { name: Icons.msgKind(ci.kind); size: 12; color: ci.tint }
                Text {
                    Layout.maximumWidth: col.width * 0.45
                    text: ci.fromId === "user" ? "You" : ci.fromName
                    color: ci.nameColor(ci.fromAgent, ci.fromId)
                    font.pixelSize: 12
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    MouseArea {
                        anchors.fill: parent
                        enabled: ci.fromAgent !== null
                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                        onClicked: Store.openAgent(ci.fromAgent)
                    }
                }
                Icon { name: "arrow-right"; size: 11; color: Theme.textFaint }
                Text {
                    Layout.fillWidth: true
                    text: ci.toId === "user" ? "You" : ci.toName
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    elide: Text.ElideRight
                }
                Badge {
                    visible: ci.msgState === "queued"
                    text: "Held"
                    iconName: "clock"
                    tint: Theme.textMuted
                    implicitHeight: 16
                }
                Badge {
                    visible: ci.kind !== "message"
                    text: ci.openQuestion ? "Open" : Theme.msgKindLabel(ci.kind)
                    tint: ci.tint
                    implicitHeight: 16
                }
                IconBtn {
                    visible: hov.hovered
                    boxSize: 18
                    iconSize: 12
                    iconName: "copy"
                    tip: "Copy message as plain text"
                    onClicked: {
                        App.copyToClipboard(Ui.plainText(ci.text))
                        Store.toast("Message copied", "", "", "success")
                    }
                }
                Text {
                    text: Fmt.time(ci.timestamp)
                    color: Theme.textFaint
                    font.pixelSize: 11
                }
                Icon {
                    visible: ci.compact && !ci.openQuestion
                    name: "chevron-down"
                    size: 12
                    color: hov.hovered ? Theme.textMuted : Theme.textFaint
                    rotation: ci.expanded ? 180 : 0
                }
            }

            Text {
                visible: ci.expanded && ci.quoted !== ""
                Layout.fillWidth: true
                text: "↳ " + Fmt.oneLine(ci.quoted)
                color: Theme.textFaint
                font.pixelSize: 11
                font.italic: true
                elide: Text.ElideRight
            }

            Text {
                visible: !ci.expanded
                Layout.fillWidth: true
                text: Fmt.oneLine(ci.text)
                color: Theme.textMuted
                font.pixelSize: 12
                elide: Text.ElideRight
            }

            Text {
                visible: ci.expanded
                Layout.fillWidth: true
                text: (Ui.colors, Ui.inlineHtml(ci.text))
                textFormat: Text.RichText
                color: Theme.textSecondary
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.2
                maximumLineCount: ci.compact ? undefined : 12 // expanded on purpose: all of it
                elide: Text.ElideRight
            }

            RowLayout {
                visible: ci.openQuestion
                Layout.fillWidth: true
                Layout.topMargin: 3
                spacing: 6
                // wraps and grows with a long answer; Enter sends, Shift+Enter for a newline
                AreaField {
                    id: answer
                    Layout.fillWidth: true
                    minHeight: 28
                    maxHeight: 140
                    submitOnEnter: true
                    area.font.pixelSize: 12
                    area.topPadding: 6
                    area.bottomPadding: 6
                    placeholderText: "Answer " + ci.fromName + " as you…"
                    onSubmitted: send()
                    function send() {
                        if (text.trim() === "") return
                        App.answerQuestion(ci.msgId, text.trim())
                        text = ""
                    }
                }
                IconBtn {
                    Layout.alignment: Qt.AlignBottom
                    boxSize: 28
                    iconName: "send"
                    iconColor: answer.text.trim() !== "" ? Theme.warning : Theme.textFaint
                    tip: "Send answer"
                    enabled: answer.text.trim() !== ""
                    onClicked: answer.send()
                }
            }
        }
    }
}
