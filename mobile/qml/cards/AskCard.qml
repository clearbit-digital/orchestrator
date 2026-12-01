import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Claude Code's AskUserQuestion: one or more questions with options (or your own answer).
// answered(answers) gets {question text: "label, label"} as the agent expects it.
Card {
    id: card
    property var agent: null
    property var questions: []             // [{question, header, options: [{label, description}], multiSelect}]
    property string requestState: "pending"
    property bool showHeader: true
    property date when: new Date()
    signal answered(var answers)
    signal declined()

    property var picks: ({})               // question index -> [labels]
    property var others: ({})              // question index -> own answer
    function chosen(i) { return picks[i] || [] }
    function toggle(i, label, multi) {
        const p = Object.assign({}, picks)
        const cur = (p[i] || []).slice()
        const at = cur.indexOf(label)
        if (multi) {
            if (at >= 0) cur.splice(at, 1); else cur.push(label)
            p[i] = cur
        } else {
            p[i] = at >= 0 ? [] : [label]
        }
        picks = p
    }
    function setOther(i, text) {
        const o = Object.assign({}, others)
        o[i] = text
        others = o
    }
    function answerFor(i) {
        const labels = chosen(i).slice()
        const own = (others[i] || "").trim()
        if (own !== "") labels.push(own)
        return labels.join(", ")
    }
    readonly property bool complete: {
        picks; others
        for (let i = 0; i < questions.length; ++i)
            if (answerFor(i) === "") return false
        return questions.length > 0
    }
    function submit() {
        if (!complete) return
        const out = {}
        for (let i = 0; i < questions.length; ++i) out[questions[i].question] = answerFor(i)
        card.answered(out)
    }

    accentColor: requestState === "pending" ? Theme.accent : "transparent"
    implicitHeight: col.implicitHeight + 2 * Theme.s4

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        CardHeader {
            visible: card.showHeader
            agent: card.agent
            action: card.questions.length > 1 ? "Asks you " + card.questions.length + " questions" : "Asks you"
            actionColor: Theme.accent
            when: card.when
        }

        Repeater {
            model: card.questions
            ColumnLayout {
                id: q
                required property var modelData
                required property int index
                readonly property bool multi: !!modelData.multiSelect
                Layout.fillWidth: true
                spacing: Theme.s2
                Badge { visible: (q.modelData.header || "") !== ""; text: q.modelData.header || ""; tint: Theme.accent }
                Text {
                    Layout.fillWidth: true
                    text: q.modelData.question
                    color: Theme.text
                    font.pixelSize: Theme.fsBody
                    wrapMode: Text.Wrap
                    lineHeight: 1.2
                }
                Repeater {
                    model: q.modelData.options || []
                    Item {
                        id: opt
                        required property var modelData
                        readonly property bool on: (card.picks, card.chosen(q.index).indexOf(modelData.label) >= 0)
                        Layout.fillWidth: true
                        implicitHeight: optCol.implicitHeight + 20
                        Rectangle {
                            anchors.fill: parent
                            radius: Theme.r3
                            color: opt.on ? Theme.alpha(Theme.accent, 0.12) : "transparent"
                            border.width: 1
                            border.color: opt.on ? Theme.alpha(Theme.accent, 0.6) : Theme.border
                        }
                        Pressable {
                            anchors.fill: parent
                            radius: Theme.r3
                            enabled: card.requestState === "pending"
                            onClicked: card.toggle(q.index, opt.modelData.label, q.multi)
                        }
                        RowLayout {
                            id: optRow
                            x: 12
                            y: 10
                            width: parent.width - 24
                            spacing: Theme.s2
                            Icon {
                                Layout.alignment: Qt.AlignTop
                                name: opt.on ? "check-circle" : "circle"
                                size: 18
                                color: opt.on ? Theme.accent : Theme.textFaint
                            }
                            ColumnLayout {
                                id: optCol
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: opt.modelData.label
                                    color: Theme.text
                                    font.pixelSize: Theme.fsLabel
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: (opt.modelData.description || "") !== ""
                                    text: opt.modelData.description || ""
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fsSmall
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }
                // your own answer
                Rectangle {
                    Layout.fillWidth: true
                    visible: card.requestState === "pending"
                    implicitHeight: Math.max(44, Math.min(160, other.implicitHeight + 2))
                    radius: 22
                    color: Theme.surfaceRaised
                    border.width: 1
                    border.color: other.activeFocus ? Theme.alpha(Theme.accent, 0.7) : Theme.border
                    ScrollView {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.s4
                        anchors.rightMargin: Theme.s4
                        TextArea {
                            id: other
                            leftPadding: 0
                            rightPadding: 0
                            topPadding: 11
                            bottomPadding: 11
                            placeholderText: "Something else…"
                            placeholderTextColor: Theme.textFaint
                            color: Theme.text
                            font.pixelSize: Theme.fsLabel
                            wrapMode: TextEdit.Wrap
                            background: null
                            onTextChanged: card.setOther(q.index, text)
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: card.requestState === "pending"
            spacing: Theme.s2
            Btn { text: "Decline"; variant: "text"; tint: Theme.textMuted; compact: true; onClicked: card.declined() }
            Item { Layout.fillWidth: true }
            Btn { text: "Send answer"; icon: "send-horizontal"; enabled: card.complete; onClicked: card.submit() }
        }
        RowLayout {
            visible: card.requestState !== "pending"
            spacing: 6
            Icon { name: card.requestState === "denied" ? "x-circle" : "check-circle"; size: 16; color: card.requestState === "denied" ? Theme.danger : Theme.success }
            Text { text: card.requestState === "denied" ? "Declined" : "Answered"; color: Theme.textMuted; font.pixelSize: Theme.fsSmall }
        }
    }
}
