import QtQuick
import QtQuick.Layouts
import Orchestrator

// A thing waiting on the human: a permission request or an open question.
Rectangle {
    id: ar
    property var entry: ({})
    readonly property bool isPermission: entry.type === "permission"
    readonly property bool isPlan: entry.type === "plan"
    readonly property bool isAsk: entry.type === "ask"
    readonly property bool fromAgent: isPermission || isPlan || isAsk
    implicitHeight: col.implicitHeight + 20
    radius: Theme.r4
    color: Theme.alpha(Theme.warning, 0.05)
    border.color: Theme.alpha(Theme.warning, 0.32)

    function answer() {
        if (answerField.text.trim() === "") return
        App.answerQuestion(ar.entry.msgId, answerField.text.trim())
        answerField.text = ""
    }

    ColumnLayout {
        id: col
        x: 12
        y: 10
        width: parent.width - 24
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                Layout.preferredWidth: 26
                Layout.preferredHeight: 26
                radius: Theme.rad(7)
                color: Theme.alpha(Theme.warning, 0.14)
                Icon {
                    anchors.centerIn: parent
                    name: ar.isPlan ? "list-checks" : ar.isPermission ? "shield-alert" : "help-circle"
                    size: 14
                    color: Theme.warning
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    Layout.fillWidth: true
                    textFormat: Text.StyledText
                    text: ar.isPlan ? "<b>" + Ui.escapeHtml(ar.entry.agentName) + "</b> has a plan ready"
                          : ar.isAsk ? "<b>" + Ui.escapeHtml(ar.entry.agentName) + "</b> has a question for you"
                          : ar.isPermission
                          ? "<b>" + Ui.escapeHtml(ar.entry.agentName) + "</b> wants to run <b>" + Ui.escapeHtml(ar.entry.toolName) + "</b>"
                          : "<b>" + Ui.escapeHtml(ar.entry.fromName) + "</b> asks <b>" + Ui.escapeHtml(ar.entry.toName) + "</b>"
                    color: Theme.text
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    text: ar.fromAgent ? Fmt.oneLine(ar.entry.summary) : Fmt.oneLine(ar.entry.text)
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    font.family: ar.isPermission ? Theme.fontMono : Theme.fontSans
                    elide: Text.ElideRight
                }
            }
            Btn {
                visible: ar.isPlan || ar.isAsk
                small: true
                variant: "primary"
                iconName: ar.isPlan ? "eye" : "message-square"
                text: ar.isPlan ? "Review" : "Answer"
                onClicked: Store.openAgent(ar.entry.agent)
            }
            Row {
                visible: ar.isPermission
                spacing: 6
                Btn {
                    small: true
                    variant: "primary"
                    text: "Allow"
                    onClicked: ar.entry.agent.respondPermission(ar.entry.requestId, "allow", "")
                }
                Btn {
                    small: true
                    variant: "danger"
                    text: "Deny"
                    onClicked: ar.entry.agent.respondPermission(ar.entry.requestId, "deny", "")
                }
                Btn {
                    small: true
                    variant: "ghost"
                    text: "Open"
                    iconName: "arrow-right"
                    trailingIcon: true
                    onClicked: Store.openAgent(ar.entry.agent)
                }
            }
        }

        RowLayout {
            visible: !ar.fromAgent
            Layout.fillWidth: true
            Layout.leftMargin: 36
            spacing: 6
            Field {
                id: answerField
                Layout.fillWidth: true
                implicitHeight: 28
                font.pixelSize: 12
                placeholderText: "Answer on " + (ar.entry.toName || "their") + "'s behalf…"
                onAccepted: ar.answer()
            }
            Btn {
                small: true
                variant: "tinted"
                tint: Theme.warning
                iconName: "send"
                text: "Answer"
                enabled: answerField.text.trim() !== ""
                onClicked: ar.answer()
            }
        }
    }
}
