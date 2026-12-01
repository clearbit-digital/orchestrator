import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OrchestratorMobile

// Start an agent: project, engine, role, model, effort, permission mode, first message.
Sheet {
    id: s
    property var data: ({})
    property string projectPath: Store.project !== "" ? Store.project : (Store.projects.length > 0 ? Store.projects[0].path : "")
    property string engine: "claude"
    property string role: "standalone"
    property string model: Store.defaultModel("claude", "standalone")
    property string effort: ""                 // "" = the model's default
    property string mode: Store.defaultMode("claude", "standalone")
    property bool worktree: false
    property bool starting: false
    title: "New agent"
    fullHeight: true

    onEngineChanged: {
        model = Store.defaultModel(engine, role)
        mode = Store.defaultMode(engine, role)
        effort = ""
    }
    onRoleChanged: {
        model = Store.defaultModel(engine, role)
        mode = Store.defaultMode(engine, role)
    }

    component Label: Text {
        color: Theme.textMuted
        font.pixelSize: Theme.fsSmall
        font.weight: Font.DemiBold
        Layout.topMargin: Theme.s3
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.leftMargin: Theme.s6
        Layout.rightMargin: Theme.s6
        spacing: Theme.s2

        Label { text: "Project"; Layout.topMargin: 0 }
        Flow {
            Layout.fillWidth: true
            spacing: Theme.s2
            Repeater {
                model: Store.projects
                Chip {
                    required property var modelData
                    text: modelData.name
                    checked: s.projectPath === modelData.path
                    tint: modelData.color
                    onClicked: s.projectPath = modelData.path
                }
            }
        }

        Label { text: "Engine" }
        Segmented {
            Layout.fillWidth: true
            value: s.engine
            model: [{ value: "claude", label: "Claude Code", icon: "glyph-cc", color: Theme.cc },
                    { value: "cmd", label: "Command Code", icon: "glyph-cmd", color: Theme.cmd }]
                  .concat(!Store.live || (Store.app && Store.app.codexAvailable)
                          ? [{ value: "codex", label: "Codex", icon: "glyph-codex", color: Theme.codex }] : [])
                  .concat(!Store.live || (Store.app && Store.app.opencodeAvailable)
                          ? [{ value: "opencode", label: "OpenCode", icon: "glyph-opencode", color: Theme.opencode }] : [])
            onPicked: (v) => s.engine = v
        }

        Label { text: "Role" }
        Segmented {
            Layout.fillWidth: true
            value: s.role
            model: [{ value: "standalone", label: "Agent", icon: "bot" },
                    { value: "orchestrator", label: "Orchestrator", icon: "network", color: Theme.orch }]
            onPicked: (v) => s.role = v
        }
        Text {
            Layout.fillWidth: true
            visible: s.role === "orchestrator"
            text: "Splits the work and starts workers; you confirm each one before it runs."
            color: Theme.textFaint
            font.pixelSize: Theme.fsCaption
            wrapMode: Text.Wrap
        }

        Label { text: "Model" }
        Flow {
            Layout.fillWidth: true
            spacing: Theme.s2
            Chip {
                icon: Icons.engine(s.engine)
                iconColor: Theme.engineColor(s.engine)
                text: Fmt.shortModel(s.model)
                chevron: true
                onClicked: Nav.openSheet("model", { engine: s.engine, value: s.model, onPicked: (v) => s.model = v })
            }
            Chip {
                icon: "gauge"
                text: Theme.effortLabel(s.effort)
                chevron: true
                onClicked: Nav.openSheet("effort", { engine: s.engine, model: s.model, value: s.effort, onPicked: (v) => s.effort = v })
            }
            Chip {
                icon: "shield"
                iconColor: Theme.permissionModeColor(s.mode)
                text: Theme.permissionModeLabel(s.mode)
                chevron: true
                onClicked: Nav.openSheet("mode", { engine: s.engine, value: s.mode, onPicked: (v) => s.mode = v })
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.topMargin: Theme.s2
            implicitHeight: Math.max(56, worktreeText.implicitHeight)
            Pressable { anchors.fill: parent; anchors.leftMargin: -8; anchors.rightMargin: -8; radius: 12; onClicked: s.worktree = !s.worktree }
            RowLayout {
                anchors.fill: parent
                spacing: Theme.s3
                Icon { name: "git-branch"; size: 20; color: Theme.textMuted }
                ColumnLayout {
                    id: worktreeText
                    Layout.fillWidth: true
                    spacing: 1
                    Text { text: "Own git worktree"; color: Theme.text; font.pixelSize: Theme.fsBody }
                    Text {
                        text: "Works on a separate branch, merged when done"
                        color: Theme.textMuted
                        font.pixelSize: Theme.fsSmall
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                    }
                }
                Toggle { checked: s.worktree; onToggled: (c) => s.worktree = c }
            }
        }

        Label { text: "First message" }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.max(120, prompt.implicitHeight + 8)
            radius: Theme.r3
            color: Theme.bg
            border.width: 1
            border.color: prompt.activeFocus ? Theme.alpha(Theme.accent, 0.6) : Theme.border
            TextArea {
                id: prompt
                anchors.fill: parent
                placeholderText: s.role === "orchestrator" ? "What should the team build?" : "What should it do?"
                placeholderTextColor: Theme.textFaint
                color: Theme.text
                font.pixelSize: Theme.fsBody
                wrapMode: TextEdit.Wrap
                background: null
                padding: 14
            }
        }
    }

    footer: Btn {
        Layout.fillWidth: true
        text: s.starting ? "Starting…" : "Start " + (s.role === "orchestrator" ? "orchestrator" : "agent")
        icon: "play"
        enabled: !s.starting && s.projectPath !== "" && (Store.live ? Link.connected : true)
        onClicked: {
            s.starting = true
            const a = Store.createAgent({ engine: s.engine, role: s.role, model: s.model, effort: s.effort, permissionMode: s.mode,
                                          projectPath: s.projectPath, prompt: prompt.text.trim(), worktree: s.worktree })
            s.starting = false
            if (!a) { Nav.snack("Couldn't start the agent"); return }
            s.close()
            Nav.openAgent(a.id)
        }
    }
}
