import QtQuick
import QtQuick.Layouts
import Orchestrator

// One embedded terminal session (shell, or an agent's interactive CLI).
Rectangle {
    id: pane
    required property string tid
    required property string title
    required property string program
    required property string args
    required property string env
    required property string cwd
    required property string agentId
    required property string kind
    required property bool running
    required property int exitCode

    readonly property var agent: agentId !== "" ? (App.agents.count, App.agentById(agentId)) : null
    readonly property bool active: Store.currentTerminal === tid && Store.view === "terminal"
    color: Theme.bgInset

    function restart() {
        term.terminate()
        const i = Store.terminalIndex(tid)
        if (i >= 0) Store.terminals.setProperty(i, "running", true)
        if (pane.agent && pane.agent.alive) pane.agent.stop()
        term.start()
        term.forceActiveFocus()
    }

    onActiveChanged: if (active) Qt.callLater(() => term.forceActiveFocus())

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // header
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: Theme.bg
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 10
                spacing: 10
                Rectangle {
                    Layout.preferredWidth: 22
                    Layout.preferredHeight: 22
                    radius: Theme.rad(6)
                    color: Theme.surfaceRaised
                    border.color: Theme.border
                    Icon { anchors.centerIn: parent; name: pane.kind === "agent" ? "terminal" : "square-terminal"; size: 13; color: Theme.textSecondary }
                }
                Text {
                    text: term.title !== "" ? term.title : pane.title
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                    Layout.maximumWidth: 360
                }
                Text {
                    Layout.fillWidth: true
                    text: (pane.program !== "" ? pane.program + " " + JSON.parse(pane.args).join(" ") : "shell") + "  ·  " + App.shortenPath(pane.cwd)
                    color: Theme.textFaint
                    font.pixelSize: 12
                    font.family: Theme.fontMono
                    elide: Text.ElideMiddle
                }
                Badge {
                    text: pane.running ? term.columns + "×" + term.rows : "exited " + pane.exitCode
                    tint: pane.running ? Theme.textMuted : (pane.exitCode === 0 ? Theme.textMuted : Theme.danger)
                    mono: true
                }
                IconBtn { iconName: "copy"; tip: "Copy selection"; shortcut: "Ctrl+Shift+C"; enabled: term.hasSelection; onClicked: term.copySelection() }
                IconBtn { iconName: "clipboard-list"; tip: "Paste"; shortcut: "Ctrl+Shift+V"; onClicked: { term.pasteClipboard(); term.forceActiveFocus() } }
                IconBtn { iconName: "refresh"; tip: pane.running ? "Restart" : "Run again"; onClicked: pane.restart() }
                IconBtn { iconName: "x"; tip: "Close terminal"; onClicked: Store.closeTerminal(pane.tid) }
            }
        }

        // agent hand-back banner
        Rectangle {
            visible: pane.kind === "agent" && pane.agent !== null
            Layout.fillWidth: true
            Layout.preferredHeight: visible ? 40 : 0
            color: pane.running ? Theme.alpha(Theme.info, 0.06) : Theme.alpha(Theme.success, 0.07)
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 10
                spacing: 8
                EngineMark { engine: pane.agent ? pane.agent.engine : "claude"; role: pane.agent ? pane.agent.role : ""; size: 18 }
                Text {
                    Layout.fillWidth: true
                    text: pane.running
                          ? (pane.agent ? pane.agent.name : "") + " is running interactively here — Orchestrator has paused its own copy."
                          : "Interactive session ended. Resume it in Orchestrator to keep the side channel and transcript view."
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                Btn {
                    small: true
                    variant: pane.running ? "secondary" : "primary"
                    iconName: "rotate-ccw"
                    text: pane.running ? "Quit & resume in app" : "Resume in app"
                    onClicked: {
                        term.terminate()
                        const a = pane.agent
                        Store.closeTerminal(pane.tid)
                        if (a) { a.resume(); Store.openAgent(a) }
                    }
                }
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            TerminalItem {
                id: term
                anchors.fill: parent
                program: pane.program
                arguments: JSON.parse(pane.args)
                environment: JSON.parse(pane.env)
                workingDirectory: pane.cwd
                fontFamily: Theme.fontMono
                fontPixelSize: 13
                background: Theme.bgInset
                foreground: Theme.codeText
                cursorColor: Theme.text
                selectionColor: Theme.alpha(Theme.accent, 0.4)
                renderScale: Store.uiScale
                Component.onCompleted: {
                    start()
                    if (pane.active) forceActiveFocus()
                }
                onFinished: (code) => Store.markTerminalExited(pane.tid, code)
            }

            // scrollbar-ish indicator for scrollback
            Rectangle {
                visible: term.scrollbackLines > 0 && term.scrollOffset > 0
                anchors.right: parent.right
                anchors.rightMargin: 3
                width: 4
                radius: Theme.rad(2)
                color: Theme.alpha("#ffffff", 0.2)
                readonly property real total: term.scrollbackLines + term.rows
                height: Math.max(24, parent.height * term.rows / total)
                y: (parent.height - height) * (1 - term.scrollOffset / Math.max(1, term.scrollbackLines))
            }
        }
    }
}
