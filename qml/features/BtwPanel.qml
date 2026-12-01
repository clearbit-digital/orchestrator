pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// "btw" side questions for an agent: ask about its session without adding anything
// to its context (answered by a throwaway fork).  Use as an inspector tab / side
// panel, or inside BtwPopover.
Rectangle {
    id: bp
    property var agent: null
    property bool showClose: false
    property bool showHeader: true
    readonly property var history: agent ? agent.btwHistory : []
    readonly property string agentName: agent ? agent.name : "the agent"
    readonly property int pendingCount: history.filter(h => h.state === "pending").length
    signal closeRequested()

    color: Theme.panelBg
    implicitWidth: Theme.inspectorWidth
    implicitHeight: 520

    function ask() {
        const q = input.text.trim()
        if (!agent || q === "") return
        agent.btw(q)
        input.text = ""
    }
    function focusInput() { input.forceActiveFocus() }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- header ---------------------------------------------------------------
        RowLayout {
            visible: bp.showHeader
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 8
            Layout.topMargin: 12
            spacing: 10
            Rectangle {
                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                radius: Theme.rad(8)
                color: Theme.alpha(Theme.info, 0.13)
                border.color: Theme.alpha(Theme.info, 0.28)
                Icon { anchors.centerIn: parent; name: "message-circle-question"; size: 15; color: Theme.info }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0
                Text {
                    text: "By the way"
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                }
                Text {
                    Layout.fillWidth: true
                    text: bp.history.length === 0 ? "Quick side questions"
                          : Fmt.plural(bp.history.length, "question") + (bp.pendingCount > 0 ? " · " + bp.pendingCount + " pending" : "")
                    color: Theme.textFaint
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
            }
            Btn {
                small: true
                variant: "ghost"
                iconName: "trash"
                text: "Clear"
                enabled: bp.history.length > 0
                onClicked: bp.agent.clearBtw()
            }
            IconBtn {
                visible: bp.showClose
                iconName: "x"
                tip: "Close"
                shortcut: "Esc"
                onClicked: bp.closeRequested()
            }
        }

        // ---- "not added to context" hint ---------------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 12
            Layout.rightMargin: 12
            Layout.topMargin: bp.showHeader ? 12 : 12
            implicitHeight: hintRow.implicitHeight + 14
            radius: Theme.r2
            color: Theme.alpha(Theme.info, 0.06)
            border.color: Theme.alpha(Theme.info, 0.18)
            RowLayout {
                id: hintRow
                x: 10
                y: 7
                width: parent.width - 20
                spacing: 8
                Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "git-fork"; size: 13; color: Theme.info }
                Text {
                    Layout.fillWidth: true
                    textFormat: Text.StyledText
                    text: "Side question — not added to <b>" + Ui.escapeHtml(bp.agentName) + "</b>'s context. "
                          + "A throwaway fork of the session answers; the agent keeps working."
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                    lineHeight: 1.15
                }
            }
        }

        // ---- Q&A ------------------------------------------------------------------
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: 8
            clip: true
            spacing: 10
            boundsBehavior: Flickable.StopAtBounds
            model: bp.history
            topMargin: 4
            bottomMargin: 12
            ScrollBar.vertical: AppScrollBar {}
            onCountChanged: Qt.callLater(positionViewAtEnd)
            onModelChanged: Qt.callLater(positionViewAtEnd)

            delegate: Rectangle {
                id: card
                required property var modelData
                required property int index
                readonly property string state_: modelData.state || "pending"
                readonly property bool isPending: state_ === "pending"
                readonly property bool isError: state_ === "error"
                x: 12
                width: list.width - 24
                height: cardCol.implicitHeight + 24
                radius: Theme.r4
                color: Theme.surface
                border.color: isError ? Theme.alpha(Theme.danger, 0.3) : Theme.border

                ColumnLayout {
                    id: cardCol
                    x: 12
                    y: 12
                    width: parent.width - 24
                    spacing: 10

                    // question
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            Layout.preferredWidth: 18
                            Layout.preferredHeight: 18
                            radius: Theme.rad(9)
                            color: Theme.alpha(Theme.accent, 0.16)
                            Text {
                                anchors.centerIn: parent
                                text: "Q"
                                color: Theme.accentHover
                                font.pixelSize: 10
                                font.weight: Font.Bold
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.question || ""
                            color: Theme.text
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            wrapMode: Text.Wrap
                            lineHeight: 1.15
                        }
                    }

                    Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSoft }

                    // pending
                    RowLayout {
                        visible: card.isPending
                        Layout.fillWidth: true
                        spacing: 8
                        Spinner { size: 13 }
                        Text {
                            Layout.fillWidth: true
                            text: "Asking a fork of the session…"
                            color: Theme.textMuted
                            font.pixelSize: 12
                        }
                    }

                    // error
                    RowLayout {
                        visible: card.isError
                        Layout.fillWidth: true
                        spacing: 8
                        Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "alert-circle"; size: 14; color: Theme.danger }
                        Text {
                            Layout.fillWidth: true
                            text: card.modelData.answer || "Couldn't get an answer."
                            color: Theme.textSecondary
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            maximumLineCount: 6
                            elide: Text.ElideRight
                        }
                    }

                    // answer
                    MarkdownView {
                        visible: !card.isPending && !card.isError
                        Layout.fillWidth: true
                        markdown: card.modelData.answer || ""
                    }

                    // footer
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            Layout.fillWidth: true
                            text: Fmt.time(card.modelData.timestamp)
                            color: Theme.textFaint
                            font.pixelSize: 11
                        }
                        Btn {
                            visible: card.isError
                            small: true
                            variant: "ghost"
                            iconName: "rotate-ccw"
                            text: "Retry"
                            onClicked: bp.agent.btw(card.modelData.question)
                        }
                        IconBtn {
                            id: copyBtn
                            property bool copied: false
                            visible: !card.isPending && !card.isError
                            boxSize: 24
                            iconSize: 13
                            iconName: copied ? "check" : "copy"
                            iconColor: copied ? Theme.success : hovered ? Theme.text : Theme.textMuted
                            tip: copied ? "Copied" : "Copy answer"
                            onClicked: {
                                App.copyToClipboard(card.modelData.answer || "")
                                copied = true
                                copyReset.restart()
                            }
                            Timer { id: copyReset; interval: 1400; onTriggered: copyBtn.copied = false }
                        }
                    }
                }
            }

            EmptyState {
                visible: list.count === 0
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 280)
                iconName: "message-circle-question"
                title: "Ask without interrupting"
                body: "Ask " + bp.agentName + " what it's doing, why it chose something, or where a file is. Nothing here goes into its conversation."
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        // ---- composer -----------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            spacing: 6
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Field {
                    id: input
                    Layout.fillWidth: true
                    iconName: "message-circle-question"
                    placeholderText: "Ask " + bp.agentName + " a side question…"
                    enabled: bp.agent !== null
                    onAccepted: bp.ask()
                    Keys.onEscapePressed: (e) => {
                        if (text !== "") { text = ""; e.accepted = true }
                        else if (bp.showClose) { bp.closeRequested(); e.accepted = true }
                        else e.accepted = false
                    }
                }
                Btn {
                    variant: "primary"
                    iconName: "send"
                    enabled: input.text.trim() !== "" && bp.agent !== null
                    tipText: "Ask (Enter)"
                    onClicked: bp.ask()
                }
            }
            Row {
                spacing: 6
                Kbd { keys: "Enter"; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: "to ask · answers come from a fork, never fed back"
                    color: Theme.textFaint
                    font.pixelSize: 11
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }
}
