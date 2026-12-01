import QtQuick
import QtQuick.Layouts
import Orchestrator

// Hand a session over to an interactive terminal (embedded) — stops the managed process first.
ModalDialog {
    id: dlg
    property var agent: null
    readonly property var cmd: agent ? agent.interactiveCommand() : ({})
    readonly property string cmdLine: cmd.program ? (cmd.program + " " + (cmd.args || []).join(" ")).trim() : ""

    title: agent ? "Open " + agent.name + " in a terminal" : ""
    subtitle: "Orchestrator stops its own process for this session, then resumes it interactively in an embedded terminal. Side-channel messages won't reach it while it runs there."
    iconName: "square-terminal"
    width: 540

    function openFor(a) {
        agent = a
        open()
    }

    FormRow {
        label: "Command"
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: cmdCol.implicitHeight + 20
            radius: Theme.r3
            color: Theme.bgInset
            border.color: Theme.border
            Column {
                id: cmdCol
                x: 12
                y: 10
                width: parent.width - 24
                spacing: 4
                Text {
                    width: parent.width
                    text: "cd " + App.shortenPath(dlg.cmd.cwd || "")
                    color: Theme.textMuted
                    font.family: Theme.fontMono
                    font.pixelSize: 12
                    elide: Text.ElideMiddle
                }
                Text {
                    width: parent.width
                    textFormat: Text.StyledText
                    text: "<span style='color:" + Theme.success + "'>$</span> " + Ui.escapeHtml(dlg.cmdLine)
                    color: Theme.text
                    font.family: Theme.fontMono
                    font.pixelSize: 12
                    wrapMode: Text.WrapAnywhere
                }
            }
        }
    }

    Row {
        visible: dlg.agent && dlg.agent.sessionId === ""
        spacing: 8
        Icon { name: "alert-triangle"; size: 14; color: Theme.warning; anchors.verticalCenter: parent.verticalCenter }
        Text {
            text: "No session id yet — this starts a fresh interactive session in the same directory."
            color: Theme.warning
            font.pixelSize: 12
            anchors.verticalCenter: parent.verticalCenter
        }
    }

    footerLeft: [
        Btn {
            variant: "ghost"
            iconName: "copy"
            text: "Copy command"
            onClicked: {
                App.copyToClipboard("cd " + dlg.cmd.cwd + " && " + dlg.cmdLine)
                Store.toast("Command copied", "Paste it into your own terminal.", "", "success")
            }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "terminal"
            text: "Stop & open terminal"
            onClicked: {
                const a = dlg.agent
                const c = dlg.cmd
                dlg.close()
                // the same session must never run in two processes
                if (a.alive || a.busy) a.stop()
                Store.openTerminal({ title: a.name, program: c.program, args: c.args || [], env: c.env || [],
                                     cwd: c.cwd, agentId: a.id, kind: "agent" })
            }
        }
    ]
}
