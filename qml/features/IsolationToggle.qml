pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import Orchestrator

// "Own git worktree" switch for the New Agent dialog.  Pass `isolation` to createAgent:
//   App.createAgent({ …, isolation: isolationToggle.isolation })
// Disabled (with a tooltip) when `cwd` isn't inside a git repository.
Rectangle {
    id: it
    property string cwd: ""                  // working directory (may start with ~)
    property string agentName: ""            // used for the branch preview
    property bool checked: false
    property string note: ""                 // optional extra line, e.g. who the isolation applies to
    readonly property string isolation: checked && isGit ? "worktree" : ""
    readonly property string dir: cwd.startsWith("~") ? App.homePath() + cwd.substring(1) : cwd
    readonly property bool dirOk: dir !== "" && App.directoryExists(dir)
    readonly property bool isGit: {
        if (!dirOk) return false
        const root = App.workspace.projectFor(dir)
        const list = App.workspace.projects
        for (let i = 0; i < list.length; ++i)
            if (list[i].path === root) return list[i].isGit === true
        return App.workspace.gitBranch(dir) !== ""
    }
    readonly property string slug: {
        const s = (agentName || "agent").toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-+|-+$/g, "")
        return (s || "agent").substring(0, 40)
    }
    signal toggled(bool checked)

    Layout.fillWidth: true
    implicitWidth: 360
    implicitHeight: row.implicitHeight + 20
    radius: Theme.r3
    color: it.checked && it.isGit ? Theme.alpha(Theme.success, 0.05) : Theme.surfaceRaised
    border.color: it.checked && it.isGit ? Theme.alpha(Theme.success, 0.3) : Theme.border
    Behavior on color { ColorAnimation { duration: Theme.dur } }
    opacity: it.isGit ? 1 : 0.75

    HoverHandler { id: hov }
    Tip {
        visible: !it.isGit && hov.hovered
        text: !it.dirOk ? "Pick an existing directory first" : "Not a git repository — worktrees need git"
    }

    RowLayout {
        id: row
        x: 12
        y: 10
        width: parent.width - 24
        spacing: 12

        Rectangle {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: 30
            Layout.preferredHeight: 30
            radius: Theme.rad(8)
            color: Theme.alpha(it.checked && it.isGit ? Theme.success : Theme.textMuted, 0.12)
            border.color: Theme.alpha(it.checked && it.isGit ? Theme.success : Theme.textMuted, 0.25)
            Icon {
                anchors.centerIn: parent
                name: "git-branch"
                size: 15
                color: it.checked && it.isGit ? Theme.success : Theme.textMuted
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3
            Text {
                text: "Own git worktree"
                color: it.isGit ? Theme.text : Theme.textMuted
                font.pixelSize: 13
                font.weight: Font.Medium
            }
            Text {
                Layout.fillWidth: true
                visible: it.isGit
                textFormat: Text.RichText
                text: "Creates branch <span style=\"font-family:'" + Theme.fontMono + "'; color:" + Theme.textSecondary + "\">orch/" + it.slug
                      + "-…</span>, keeps the main checkout untouched."
                color: Theme.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: it.isGit && it.note !== ""
                text: it.note
                color: Theme.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: !it.isGit
                text: !it.dirOk ? (it.cwd.trim() === "" ? "Choose a working directory to enable" : "Directory not found") : "Not available — " + App.shortenPath(it.dir) + " isn't a git repository"
                color: Theme.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
        Toggle {
            Layout.alignment: Qt.AlignVCenter
            enabled: it.isGit
            checked: it.checked && it.isGit
            onToggled: {
                const on = checked
                it.checked = on
                checked = Qt.binding(() => it.checked && it.isGit)
                it.toggled(on)
            }
        }
    }
}
