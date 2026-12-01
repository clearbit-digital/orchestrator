import QtQuick
import QtQuick.Layouts
import Orchestrator

// Claude Code's AskUserQuestion tool: pick options (or type "Other") and submit.
Rectangle {
    id: qc
    property var agent: null
    property string requestId
    property string permissionState: "pending"
    property var questions: []        // [{question, header, options:[{label, description}], multiSelect}]
    property var answers: ({})        // meta.answers once answered
    readonly property bool pending: permissionState === "pending"

    // picks[i] = array of chosen labels; others[i] = free text
    property var picks: ({})
    property var others: ({})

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
            if (at < 0) { const o = Object.assign({}, others); o[i] = ""; others = o }
        }
        picks = p
    }
    function setOther(i, text, multi) {
        const o = Object.assign({}, others)
        o[i] = text
        others = o
        if (!multi && text.trim() !== "") {
            const p = Object.assign({}, picks)
            p[i] = []
            picks = p
        }
    }
    function answerFor(i) {
        const labels = chosen(i).slice()
        const o = (others[i] || "").trim()
        if (o !== "") labels.push(o)
        return labels.join(", ")
    }
    readonly property bool complete: {
        picks; others
        for (let i = 0; i < questions.length; ++i)
            if (answerFor(i) === "") return false
        return questions.length > 0
    }
    function submit() {
        if (!complete || !agent) return
        const out = {}
        for (let i = 0; i < questions.length; ++i) out[questions[i].question] = answerFor(i)
        agent.answerToolQuestion(requestId, out)
    }

    implicitHeight: col.implicitHeight + 28
    radius: Theme.r5
    color: pending ? Theme.alpha(Theme.accent, 0.06) : Theme.surface
    border.color: pending ? Theme.alpha(Theme.accent, 0.45) : Theme.border

    ColumnLayout {
        id: col
        x: 14
        y: 14
        width: parent.width - 28
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                Layout.fillWidth: true // up to its natural width; shrinks (elided) before the note does
                Layout.maximumWidth: Math.ceil(implicitWidth)
                text: qc.pending ? (qc.agent ? qc.agent.name + " has " : "") + (qc.questions.length > 1 ? qc.questions.length + " questions" : "a question")
                                 : "Answered"
                color: Theme.text
                font.pixelSize: 14
                font.weight: Font.DemiBold
                elide: Text.ElideMiddle
            }
            Badge {
                visible: !qc.pending
                text: qc.permissionState === "denied" ? "Skipped" : "Sent"
                tint: qc.permissionState === "denied" ? Theme.textMuted : Theme.success
                iconName: qc.permissionState === "denied" ? "ban" : "check"
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: qc.pending
                text: "The agent is paused until you answer"
                color: Theme.textFaint
                font.pixelSize: 12
            }
        }

        Repeater {
            model: qc.questions
            delegate: ColumnLayout {
                id: qd
                required property var modelData
                required property int index
                readonly property bool multi: modelData.multiSelect === true
                readonly property string given: qc.answers && qc.answers[modelData.question] !== undefined ? String(qc.answers[modelData.question]) : ""
                Layout.fillWidth: true
                spacing: 8

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Badge {
                        visible: !!qd.modelData.header
                        text: qd.modelData.header || ""
                        tint: Theme.accent
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qd.modelData.question
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        wrapMode: Text.Wrap
                    }
                    Text {
                        visible: qc.pending && qd.multi
                        text: "choose any"
                        color: Theme.textFaint
                        font.pixelSize: 11
                    }
                }

                // answered: show the result
                RowLayout {
                    visible: !qc.pending && qd.given !== ""
                    Layout.fillWidth: true
                    spacing: 6
                    Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 2; name: "corner-down-left"; size: 13; color: Theme.success }
                    Text {
                        Layout.fillWidth: true
                        text: qd.given
                        color: Theme.success
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        wrapMode: Text.Wrap
                    }
                }

                // pending: options
                Repeater {
                    model: qc.pending ? (qd.modelData.options || []) : []
                    delegate: Rectangle {
                        id: opt
                        required property var modelData
                        readonly property bool on: qc.chosen(qd.index).indexOf(modelData.label) >= 0
                        Layout.fillWidth: true
                        implicitHeight: optCol.implicitHeight + 16
                        radius: Theme.r3
                        color: on ? Theme.alpha(Theme.accent, 0.12) : optMa.containsMouse ? Theme.surfaceHover : Theme.surfaceRaised
                        border.color: on ? Theme.alpha(Theme.accent, 0.7) : optMa.containsMouse ? Theme.borderStrong : Theme.border
                        Behavior on color { ColorAnimation { duration: Theme.durFast } }
                        MouseArea {
                            id: optMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: qc.toggle(qd.index, opt.modelData.label, qd.multi)
                        }
                        RowLayout {
                            id: optCol
                            x: 12
                            y: 8
                            width: parent.width - 24
                            spacing: 10
                            Rectangle {
                                Layout.alignment: Qt.AlignTop
                                Layout.topMargin: 1
                                implicitWidth: 16; implicitHeight: 16
                                radius: Theme.rad(qd.multi ? 4 : 8)
                                color: opt.on ? Theme.accent : "transparent"
                                border.color: opt.on ? Theme.accent : Theme.borderStrong
                                border.width: 1.5
                                Icon { anchors.centerIn: parent; visible: opt.on && qd.multi; name: "check"; size: 11; color: "#ffffff" }
                                Rectangle { anchors.centerIn: parent; visible: opt.on && !qd.multi; width: 6; height: 6; radius: Theme.rad(3); color: "#ffffff" }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: opt.modelData.label
                                    color: Theme.text
                                    font.pixelSize: 13
                                    font.weight: opt.on ? Font.DemiBold : Font.Medium
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    visible: !!opt.modelData.description
                                    Layout.fillWidth: true
                                    text: opt.modelData.description || ""
                                    color: Theme.textMuted
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                        }
                    }
                }
                // free-text answer: wraps and grows, Enter submits, Shift+Enter for a newline
                AreaField {
                    visible: qc.pending
                    Layout.fillWidth: true
                    minHeight: Theme.controlHeight
                    maxHeight: 160
                    submitOnEnter: true
                    placeholderText: "Other — type your own answer…"
                    Component.onCompleted: text = qc.others[qd.index] || ""
                    onTextChanged: if (text !== (qc.others[qd.index] || "")) qc.setOther(qd.index, text, qd.multi)
                    onSubmitted: qc.submit()
                }
            }
        }

        RowLayout {
            visible: qc.pending
            Layout.fillWidth: true
            spacing: 8
            Btn {
                variant: "primary"
                iconName: "send"
                text: qc.questions.length > 1 ? "Submit answers" : "Submit answer"
                enabled: qc.complete
                onClicked: qc.submit()
            }
            Btn {
                variant: "ghost"
                text: "Skip"
                tipText: "Decline — the agent continues without an answer"
                onClicked: if (qc.agent) qc.agent.respondPermission(qc.requestId, "deny", "")
            }
            Item { Layout.fillWidth: true }
        }
    }
}
