pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import Orchestrator

// Chip showing the git worktree branch an agent works on, with a menu:
// copy path / copy branch / open shell there / remove worktree… (confirm, force on failure).
// Hidden when the agent has no worktree.
AbstractButton {
    id: c
    property var agent: null
    property bool removed: false               // set after a successful removal (paths are constant on Agent)
    readonly property string branch: agent ? (agent.worktreeBranch || "") : ""
    readonly property string path: agent ? (agent.worktreePath || "") : ""
    signal worktreeRemoved(string path)
    function requestRemove() { confirm.open() }

    visible: branch !== ""
    implicitHeight: 24
    implicitWidth: row.implicitWidth + 16
    hoverEnabled: true
    onAgentChanged: removed = false
    onClicked: menu.popup(c, 0, c.height + 4)

    background: Rectangle {
        radius: Theme.r2
        color: menu.visible ? Theme.alpha(Theme.success, 0.16)
             : c.down ? Theme.alpha(Theme.success, 0.18)
             : c.hovered ? Theme.alpha(Theme.success, 0.12) : Theme.alpha(Theme.success, 0.07)
        border.color: c.removed ? Theme.border : Theme.alpha(Theme.success, c.hovered || menu.visible ? 0.4 : 0.25)
        Behavior on color { ColorAnimation { duration: Theme.durFast } }
    }
    contentItem: Item {
        Row {
            id: row
            anchors.centerIn: parent
            spacing: 5
            Icon {
                name: "git-branch"
                size: 13
                color: c.removed ? Theme.textFaint : Theme.success
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: c.branch
                color: c.removed ? Theme.textFaint : (c.hovered ? Theme.text : Theme.textSecondary)
                font.pixelSize: 12
                font.family: Theme.fontMono
                font.strikeout: c.removed
                elide: Text.ElideMiddle
                width: Math.min(implicitWidth, 220)
                anchors.verticalCenter: parent.verticalCenter
            }
            Icon {
                name: "chevron-down"
                size: 12
                color: Theme.textFaint
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }
    Tip {
        visible: c.hovered && !menu.visible
        text: c.removed ? "Worktree removed — branch kept" : "Own worktree · " + App.shortenPath(c.path)
    }

    AppMenu {
        id: menu
        implicitWidth: 250
        AppMenuItem {
            text: "Copy worktree path"
            iconName: "folder"
            enabled: !c.removed
            hint: App.shortenPath(c.path)
            onTriggered: {
                App.copyToClipboard(c.path)
                Store.toast("Path copied", App.shortenPath(c.path), "", "success")
            }
        }
        AppMenuItem {
            text: "Copy branch name"
            iconName: "copy"
            onTriggered: {
                App.copyToClipboard(c.branch)
                Store.toast("Branch copied", c.branch, "", "success")
            }
        }
        AppMenuItem {
            text: "Open shell in worktree"
            iconName: "square-terminal"
            enabled: !c.removed
            onTriggered: Store.openTerminal({ title: c.branch, cwd: c.path, kind: "shell" })
        }
        AppMenuSeparator {}
        AppMenuItem {
            text: "Remove worktree…"
            iconName: "trash"
            danger: true
            enabled: !c.removed
            onTriggered: confirm.open()
        }
    }

    ConfirmActionDialog {
        id: confirm
        title: "Remove worktree?"
        subtitle: c.agent ? c.agent.name : ""
        message: "Deletes the worktree directory. The branch <b>" + Ui.escapeHtml(c.branch) + "</b> and its commits are kept, so it can still be merged."
                 + (c.agent && c.agent.alive ? "<br><br>The agent is still running — it will be stopped first." : "")
        detail: c.path
        confirmText: c.agent && c.agent.alive ? "Stop agent & remove" : "Remove worktree"
        confirmIcon: "trash"
        altText: "Force remove"
        property bool running: false
        function run(force) {
            if (running) return
            running = true
            if (c.agent && c.agent.alive) c.agent.stop()
            const path = c.path, branch = c.branch
            App.workspace.removeWorktree(path, force, err => {
                running = false
                if (err !== "") {
                    error = err + (force ? "" : "\n\nForce removal discards uncommitted changes in the worktree.")
                    return
                }
                c.removed = true
                c.worktreeRemoved(path)
                Store.toast("Worktree removed", "Branch " + branch + " kept", "", "success")
                close()
            })
        }
        onConfirmed: run(false)
        onAltConfirmed: run(true)
    }
}
