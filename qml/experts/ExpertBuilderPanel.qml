pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// "Build with AI" side panel: starts an expert-builder agent (App.workspace.startExpertBuilder) that
// interviews you, then writes the preprompt and SKILL.md files and saves the expert itself.
//   ExpertBuilderPanel { refineId: page.selectedId; refineName: …; onAgentStarted: (a) => … }
Rectangle {
    id: bp
    property string refineId: ""             // expert that "Refine" works on ("" = none selected)
    property string refineName: ""
    property bool refine: false              // refine the selected expert instead of building a new one
    property string engine: App.claudeAvailable || !App.cmdAvailable ? "claude" : "cmd"
    property string model: ""
    property string project: ""
    signal agentStarted(var agent)
    signal closeRequested()

    readonly property bool engineOk: App.engineAvailable(engine)
    readonly property bool refining: refine && refineId !== ""
    readonly property var projectChoices: {
        const l = [""].concat(App.workspace.projects.map(p => p.path))
        if (project !== "" && l.indexOf(project) < 0) l.push(project)
        return l
    }

    function focusGoal() { goalArea.area.forceActiveFocus() }
    function prefill(goal) {
        goalArea.text = goal
        focusGoal()
        goalArea.area.cursorPosition = goal.length
    }
    function start() {
        if (!engineOk) return
        const a = App.workspace.startExpertBuilder(engine, model.trim(), project, goalArea.text.trim(), refining ? refineId : "")
        if (!a) {
            Store.toast("Couldn't start the expert builder", Theme.engineName(engine) + " is not available", "", "error")
            return
        }
        goalArea.text = ""
        Store.toast(refining ? "Refining “" + refineName + "”" : "Expert builder started",
                    "Answer its questions — it saves the expert here when you're done.", a.id, "success")
        agentStarted(a)
    }

    color: Theme.panelBg

    FolderDialog {
        id: folderDialog
        title: "Project the expert works in"
        currentFolder: Ui.fileUrl(bp.project !== "" ? bp.project : App.defaultCwd)
        onAccepted: bp.project = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
    }

    // soft glow at the top
    Rectangle {
        width: parent.width
        height: 140
        gradient: Gradient {
            GradientStop { position: 0; color: Theme.alpha(Theme.orch, 0.09) }
            GradientStop { position: 1; color: Theme.alpha(Theme.orch, 0) }
        }
    }

    Flickable {
        id: flick
        anchors.fill: parent
        clip: true
        contentHeight: col.implicitHeight + 36
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}

        ColumnLayout {
            id: col
            x: 18
            y: 18
            width: flick.width - 36
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Rectangle {
                    Layout.preferredWidth: 30
                    Layout.preferredHeight: 30
                    radius: Theme.rad(8)
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: Theme.orchA }
                        GradientStop { position: 1; color: Theme.orchB }
                    }
                    Icon { anchors.centerIn: parent; name: "sparkles"; size: 15; color: "#ffffff" }
                }
                Text {
                    Layout.fillWidth: true
                    text: bp.refining ? "Refine with AI" : "Build with AI"
                    color: Theme.text
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                }
                IconBtn {
                    iconName: "x"
                    tip: "Hide panel"
                    boxSize: 24
                    iconSize: 14
                    onClicked: bp.closeRequested()
                }
            }
            Text {
                Layout.fillWidth: true
                Layout.topMargin: -6
                text: bp.refining
                      ? "An agent reviews “" + bp.refineName + "” with you, then rewrites its preprompt and skills."
                      : "An agent interviews you about the specialist you need, then writes its preprompt and SKILL.md files and saves it here."
                color: Theme.textMuted
                font.pixelSize: 12
                wrapMode: Text.Wrap
                lineHeight: 1.2
            }

            // new / refine switch (only when an expert is selected)
            Segmented {
                visible: bp.refineId !== ""
                Layout.fillWidth: true
                options: [
                    { value: false, label: "New expert", icon: "plus" },
                    { value: true, label: "Refine selected", icon: "pencil" }
                ]
                value: bp.refine
                onActivated: (v) => { bp.refine = v; value = Qt.binding(() => bp.refine) }
            }

            FormRow {
                label: "Engine"
                Segmented {
                    Layout.fillWidth: true
                    options: [
                        { value: "claude", label: "Claude Code", icon: "glyph-cc", tint: Theme.cc, enabled: App.claudeAvailable },
                        { value: "cmd", label: "Command Code", icon: "glyph-cmd", tint: Theme.cmd, enabled: App.cmdAvailable },
                        { value: "codex", label: "Codex", icon: "glyph-codex", tint: Theme.codex, enabled: App.codexAvailable },
                        { value: "opencode", label: "OpenCode", icon: "glyph-opencode", tint: Theme.opencode, enabled: App.opencodeAvailable }
                    ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", icon: "glyph-ollama", tint: Theme.ollama }] : [])
                    value: bp.engine
                    onActivated: (v) => { bp.engine = v; bp.model = ""; value = Qt.binding(() => bp.engine) }
                }
            }
            FormRow {
                label: "Model"
                hint: "rated & favourites first"
                ModelChoice {
                    Layout.fillWidth: true
                    engine: bp.engine
                    model: bp.model
                    onEdited: (m) => bp.model = m
                }
            }
            FormRow {
                label: "Project"
                hint: "optional"
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Combo {
                        id: projectCombo
                        Layout.fillWidth: true
                        iconName: "folder"
                        model: bp.projectChoices
                        labelFn: (v) => v === "" ? "Any project" : (Ui.fileName(v) || v)
                        hintFn: (v) => v === "" ? "A general expert, not tied to one repo" : App.shortenPath(v)
                        popupWidth: 280
                        currentIndex: Math.max(0, bp.projectChoices.indexOf(bp.project))
                        onActivated: (i) => {
                            bp.project = bp.projectChoices[i]
                            projectCombo.currentIndex = Qt.binding(() => Math.max(0, bp.projectChoices.indexOf(bp.project)))
                        }
                    }
                    IconBtn {
                        boxSize: 32
                        iconName: "folder-open"
                        tip: "Browse…"
                        onClicked: folderDialog.open()
                    }
                }
            }
            FormRow {
                label: bp.refining ? "What to change" : "Goal"
                hint: bp.refining ? "optional" : ""
                AreaField {
                    id: goalArea
                    Layout.fillWidth: true
                    minHeight: 104
                    maxHeight: 200
                    placeholderText: bp.refining
                        ? "e.g. it keeps forgetting to apply transforms before export — add a checklist skill"
                        : "e.g. a Blender low-poly prop modeller that exports .glb into assets/models"
                    onSubmitted: bp.start()
                }
            }
            Btn {
                Layout.fillWidth: true
                Layout.topMargin: 2
                variant: "primary"
                iconName: "sparkles"
                text: bp.refining ? "Start refining" : "Start building"
                shortcutHint: "Ctrl+Enter"
                enabled: bp.engineOk
                tipText: bp.engineOk ? "" : Theme.engineName(bp.engine) + " is not installed"
                onClicked: bp.start()
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "shield-check"; size: 13; color: Theme.textFaint }
                Text {
                    Layout.fillWidth: true
                    text: bp.engine === "cmd" ? "Runs in plan mode — it reads your project but won't change it."
                                              : "Runs in Ask mode — you approve every edit or command it wants to run."
                    color: Theme.textFaint
                    font.pixelSize: 11
                    wrapMode: Text.Wrap
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.topMargin: 4; Layout.preferredHeight: 1; color: Theme.border }
            SectionHeader { Layout.fillWidth: true; text: "How it works" }
            Repeater {
                model: [
                    ["1", "Interview", "What the expert produces, which tools and folders it uses, what “done” looks like."],
                    ["2", "Write", "It drafts the preprompt plus one SKILL.md per repeatable procedure."],
                    ["3", "Save", "The expert appears in this library, ready for backlogs and new agents."]
                ]
                delegate: RowLayout {
                    id: step
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 10
                    Rectangle {
                        Layout.alignment: Qt.AlignTop
                        Layout.preferredWidth: 20
                        Layout.preferredHeight: 20
                        radius: Theme.rad(10)
                        color: Theme.alpha(Theme.orch, 0.14)
                        border.color: Theme.alpha(Theme.orch, 0.3)
                        Text {
                            anchors.centerIn: parent
                            text: step.modelData[0]
                            color: Theme.orch
                            font.pixelSize: 10
                            font.weight: Font.Bold
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text { text: step.modelData[1]; color: Theme.textSecondary; font.pixelSize: 12; font.weight: Font.DemiBold }
                        Text {
                            Layout.fillWidth: true
                            text: step.modelData[2]
                            color: Theme.textFaint
                            font.pixelSize: 11
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
    }
}
