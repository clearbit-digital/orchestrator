pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Rewind an agent to just before one of your messages: restore the files it changed since
// then, rewind the conversation (continued on a fork/branch; the original session is kept),
// or both. The message goes back into the composer so it can be edited and resent.
//   rewindDialog.openFor(agent, itemId, text)
ModalDialog {
    id: dlg
    property var agent: null
    property string itemId: ""
    property string messageText: ""
    property var info: null          // rewindPreview result, null while loading
    property string mode: "both"     // both | conversation | files
    property bool working: false
    property string error: ""

    readonly property bool loading: info === null
    readonly property bool canRewind: info !== null && info.canRewind === true
    readonly property bool filesOk: canRewind && info.filesAvailable === true
    readonly property var files: canRewind && info.files ? info.files : []
    readonly property bool hasFiles: files.length > 0

    title: "Rewind"
    subtitle: agent ? "Go back to before this message in " + agent.name : ""
    iconName: "rotate-ccw"
    width: 580
    height: Math.min(implicitHeight, fitHeight)
    bodySpacing: 14

    function openFor(a, id, text) {
        agent = a
        itemId = id
        messageText = text
        info = null
        error = ""
        working = false
        open()
        a.previewRewind(id)
    }
    function run() {
        if (!canRewind || working) return
        working = true
        error = ""
        agent.rewind(itemId, mode !== "files", mode !== "conversation")
    }

    Connections {
        target: dlg.agent
        function onRewindPreview(id, i) {
            if (id !== dlg.itemId) return
            dlg.info = i
            dlg.mode = i.filesAvailable && (i.files || []).length > 0 ? "both" : "conversation"
        }
        function onRewound(id, text, summary) {
            if (id !== dlg.itemId) return
            dlg.working = false
            if (dlg.mode !== "files")
                Store.composerFillRequested(dlg.agent.id, text)
            Store.toast("Rewound " + dlg.agent.name, summary, dlg.agent.id, "success")
            dlg.close()
        }
        function onRewindFailed(id, err) {
            if (id !== dlg.itemId) return
            dlg.working = false
            dlg.error = err
        }
    }

    // ---- the message ---------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: quote.implicitHeight + 20
        radius: Theme.r3
        color: Theme.surfaceRaised
        border.color: Theme.border
        Rectangle { width: 3; height: parent.height - 16; x: 8; y: 8; radius: Theme.rad(1.5); color: Theme.accent }
        Text {
            id: quote
            x: 20
            y: 10
            width: parent.width - 32
            text: dlg.messageText
            color: Theme.textSecondary
            font.pixelSize: 13
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
        }
    }

    // ---- loading / not possible ----------------------------------------------------------
    RowLayout {
        visible: dlg.loading
        Layout.fillWidth: true
        spacing: 8
        Spinner { size: 14 }
        Text { text: "Checking what changed since this message…"; color: Theme.textMuted; font.pixelSize: 13 }
    }
    Text {
        visible: !dlg.loading && !dlg.canRewind
        Layout.fillWidth: true
        text: dlg.info ? (dlg.info.reason || "This message can't be rewound to.") : ""
        color: Theme.warning
        font.pixelSize: 13
        wrapMode: Text.Wrap
    }

    // ---- what to rewind ------------------------------------------------------------------
    ColumnLayout {
        visible: dlg.canRewind
        Layout.fillWidth: true
        spacing: 8
        Repeater {
            model: [
                { value: "both", label: "Code and conversation", icon: "history",
                  hint: "Undo the file changes and continue the chat from before this message", needsFiles: true },
                { value: "conversation", label: "Conversation only", icon: "message-square",
                  hint: "Keep the files as they are; continue the chat from before this message", needsFiles: false },
                { value: "files", label: "Code only", icon: "file-pen",
                  hint: "Undo the file changes; keep the conversation", needsFiles: true }
            ]
            delegate: Rectangle {
                id: opt
                required property var modelData
                readonly property bool selected: dlg.mode === modelData.value
                readonly property bool available: !modelData.needsFiles || (dlg.filesOk && dlg.hasFiles)
                Layout.fillWidth: true
                implicitHeight: 52
                radius: Theme.r3
                opacity: available ? 1 : 0.45
                color: selected ? Theme.alpha(Theme.accent, 0.08) : optMa.containsMouse && available ? Theme.surfaceHover : Theme.surfaceRaised
                border.color: selected ? Theme.alpha(Theme.accent, 0.6) : Theme.border
                border.width: selected ? 1.5 : 1
                MouseArea {
                    id: optMa
                    anchors.fill: parent
                    hoverEnabled: true
                    enabled: opt.available
                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ForbiddenCursor
                    onClicked: dlg.mode = opt.modelData.value
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 10
                    Icon { name: opt.modelData.icon; size: 16; color: opt.selected ? Theme.accent : Theme.textMuted }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text { text: opt.modelData.label; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
                        Text {
                            Layout.fillWidth: true
                            text: opt.available ? opt.modelData.hint
                                  : !dlg.filesOk ? (dlg.info && dlg.info.filesReason ? dlg.info.filesReason : "File changes can't be restored for this message")
                                  : "No file changes since this message"
                            color: Theme.textMuted
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                    }
                    Rectangle {
                        implicitWidth: 16; implicitHeight: 16; radius: Theme.rad(8)
                        color: opt.selected ? Theme.accent : "transparent"
                        border.color: opt.selected ? Theme.accent : Theme.borderStrong
                        border.width: 1.5
                        Icon { anchors.centerIn: parent; visible: opt.selected; name: "check"; size: 11; color: "#111" }
                    }
                }
            }
        }
    }

    // ---- files that will be restored ---------------------------------------------------------
    ColumnLayout {
        visible: dlg.canRewind && dlg.hasFiles && dlg.mode !== "conversation"
        Layout.fillWidth: true
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Text {
                text: Fmt.plural(dlg.files.length, "file") + " will be restored"
                color: Theme.textSecondary
                font.pixelSize: 12
                font.weight: Font.Medium
            }
            Text {
                visible: dlg.info && ((dlg.info.insertions || 0) > 0 || (dlg.info.deletions || 0) > 0)
                text: dlg.info ? "+" + (dlg.info.insertions || 0) + " −" + (dlg.info.deletions || 0) : ""
                color: Theme.textMuted
                font.pixelSize: 12
                font.family: Theme.fontMono
            }
        }
        Repeater {
            model: dlg.files.slice(0, 8)
            delegate: Text {
                required property var modelData
                Layout.fillWidth: true
                text: App.shortenPath(String(modelData))
                color: Theme.textMuted
                font.pixelSize: 12
                font.family: Theme.fontMono
                elide: Text.ElideMiddle
            }
        }
        Text {
            visible: dlg.files.length > 8
            text: "and " + (dlg.files.length - 8) + " more"
            color: Theme.textFaint
            font.pixelSize: 12
        }
    }

    Text {
        visible: dlg.canRewind
        Layout.fillWidth: true
        text: (dlg.mode !== "files" ? "The conversation continues on a branch; the original session is kept. Your message goes back into the message box. " : "")
              + (dlg.mode !== "conversation" ? "Only changes made with the agent's file tools are tracked, not ones made by shell commands." : "")
        color: Theme.textFaint
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }

    Text {
        visible: dlg.error !== ""
        Layout.fillWidth: true
        text: dlg.error
        color: Theme.danger
        font.pixelSize: 12
        wrapMode: Text.Wrap
    }

    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "rotate-ccw"
            text: dlg.working ? "Rewinding…" : "Rewind"
            enabled: dlg.canRewind && !dlg.working
            onClicked: dlg.run()
        }
    ]
}
