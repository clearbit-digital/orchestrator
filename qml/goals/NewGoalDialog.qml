pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

// "New goal": objective, project, engine + model (favourites / tiers), an optional expert, permissions,
// turn cap → App.goals.startGoal(…) (starts a "goal" agent and makes it current).
//   NewGoalDialog { id: ng; onGoalStarted: (goalId, agent) => Store.openAgent(agent) }   …   ng.openFor(cwd)
ModalDialog {
    id: dlg
    property string engine: App.claudeAvailable || !App.cmdAvailable ? "claude" : "cmd"
    property string model: ""
    property string expertId: ""
    property string permissionMode: ""
    property int maxTurns: 30
    property bool starting: false
    // parallel blocks: the agent leads; each todo runs in a fresh worker agent
    property bool parallel: false
    property string workerEngine: ""      // "" = same as the lead
    property string workerModel: ""
    property int maxParallel: 3
    readonly property string effWorkerEngine: workerEngine !== "" ? workerEngine : effEngine
    signal goalStarted(string goalId, var agent)

    readonly property var experts: App.workspace.experts
    readonly property var expertChoices: [""].concat(experts.map(e => e.id))
    readonly property var expert: {
        for (const e of experts) if (e.id === expertId) return e
        return null
    }
    readonly property string effEngine: engine
    readonly property bool engineOk: App.engineAvailable(effEngine)
    readonly property string cwdPath: expand(dirCombo.editText.trim())
    readonly property bool cwdOk: cwdPath !== "" && App.directoryExists(cwdPath)
    readonly property bool canStart: objectiveArea.text.trim() !== "" && cwdOk && engineOk && !starting
    readonly property var modes: [""].concat(App.permissionModesFor(effEngine))

    function expand(p) { return p.startsWith("~") ? App.homePath() + p.substring(1) : p }
    function openFor(cwd, objective) {
        const dirs = App.workspace.projects.map(p => p.path)
        for (const d of App.recentDirectories()) if (dirs.indexOf(d) < 0) dirs.push(d)
        if (cwd && dirs.indexOf(cwd) < 0) dirs.unshift(cwd)
        dirCombo.model = dirs.length > 0 ? dirs : [App.defaultCwd]
        dirCombo.editText = App.shortenPath(cwd || (dirs.length > 0 ? dirs[0] : App.defaultCwd))
        objectiveArea.text = objective || ""
        engine = App.claudeAvailable || !App.cmdAvailable ? "claude" : "cmd"
        model = ""
        expertId = ""
        permissionMode = ""
        maxTurns = 30
        starting = false
        parallel = false
        workerEngine = ""
        workerModel = ""
        maxParallel = 3
        open()
    }
    function start() {
        if (!canStart) return
        starting = true
        const opts = {
            objective: objectiveArea.text.trim(), cwd: cwdPath, maxTurns: maxTurns
        }
        opts.engine = engine
        if (expertId !== "") opts.expertId = expertId
        if (model.trim() !== "") opts.model = model.trim()
        if (permissionMode !== "") opts.permissionMode = permissionMode
        if (parallel) {
            opts.parallel = true
            opts.maxParallel = maxParallel
            if (workerEngine !== "") opts.workerEngine = workerEngine
            if (workerModel.trim() !== "") opts.workerModel = workerModel.trim()
        }
        const id = App.goals.startGoal(opts)
        starting = false
        if (!id) {
            Store.toast("Couldn't start the goal", Theme.engineName(effEngine) + " may not be available", "", "error")
            return
        }
        const g = App.goals.goal(id)
        close()
        goalStarted(id, g.agentId ? App.agentById(g.agentId) : null)
    }

    title: "New goal"
    subtitle: "One agent pursues the objective over many turns: it plans its own todos and is pushed to continue after each turn until it's done."
    iconName: "target"
    iconTint: "#38bdf8"
    width: 620
    onOpened: objectiveArea.area.forceActiveFocus()

    Shortcut {
        enabled: dlg.opened
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        onActivated: dlg.start()
    }
    FolderDialog {
        id: folderDialog
        title: "Working directory"
        currentFolder: Ui.fileUrl(dlg.cwdOk ? dlg.cwdPath : App.defaultCwd)
        onAccepted: dirCombo.editText = App.shortenPath(decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, "")))
    }

    FormRow {
        label: "Objective"
        hint: "outcome, not steps"
        AreaField {
            id: objectiveArea
            Layout.fillWidth: true
            minHeight: 96
            maxHeight: 200
            placeholderText: "e.g. Make the map layout more realistic — rivers follow the terrain"
            onSubmitted: dlg.start()
        }
    }

    FormRow {
        label: "Project"
        error: dlg.cwdPath === "" ? "Required" : !dlg.cwdOk ? "Directory not found" : ""
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Combo {
                id: dirCombo
                Layout.fillWidth: true
                editable: true
                mono: true
                iconName: "folder"
                labelFn: (v) => App.shortenPath(v)
                onActivated: (i) => editText = App.shortenPath(model[i])
            }
            Btn {
                iconName: "folder-open"
                text: "Browse…"
                onClicked: folderDialog.open()
            }
        }
    }

    FormRow {
        label: "Expert"
        hint: "optional — supplies the preprompt and skills"
        Combo {
            Layout.fillWidth: true
            iconName: "graduation-cap"
            model: dlg.expertChoices
            popupWidth: 420
            labelFn: (v) => {
                if (v === "") return "No expert"
                for (const e of dlg.experts) if (e.id === v) return e.name
                return "Missing expert"
            }
            hintFn: (v) => {
                if (v === "") return "A plain agent"
                for (const e of dlg.experts) if (e.id === v)
                    return (e.skills || []).length ? Fmt.plural(e.skills.length, "skill") : "No skills"
                return ""
            }
            tintFn: (v) => {
                for (const e of dlg.experts) if (e.id === v) return "#e879c6"
                return Theme.textFaint
            }
            currentIndex: Math.max(0, dlg.expertChoices.indexOf(dlg.expertId))
            onActivated: (i) => {
                dlg.expertId = dlg.expertChoices[i]
                currentIndex = Qt.binding(() => Math.max(0, dlg.expertChoices.indexOf(dlg.expertId)))
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        FormRow {
            Layout.preferredWidth: 1
            label: "Engine"
            Segmented {
                Layout.fillWidth: true
                options: [
                    { value: "claude", label: "Claude Code", icon: "glyph-cc", tint: Theme.cc, enabled: App.claudeAvailable },
                    { value: "cmd", label: "Command Code", icon: "glyph-cmd", tint: Theme.cmd, enabled: App.cmdAvailable },
                    { value: "codex", label: "Codex", icon: "glyph-codex", tint: Theme.codex, enabled: App.codexAvailable },
                    { value: "opencode", label: "OpenCode", icon: "glyph-opencode", tint: Theme.opencode, enabled: App.opencodeAvailable }
                ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", icon: "glyph-ollama", tint: Theme.ollama }] : [])
                value: dlg.effEngine
                onActivated: (v) => {
                    if (v !== dlg.engine) { dlg.engine = v; dlg.model = ""; dlg.permissionMode = "" }
                    value = Qt.binding(() => dlg.effEngine)
                }
            }
        }
        FormRow {
            Layout.preferredWidth: 1
            label: "Model"
            ModelChoice {
                Layout.fillWidth: true
                engine: dlg.effEngine
                model: dlg.model
                onEdited: (m) => dlg.model = m
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        FormRow {
            Layout.preferredWidth: 3
            label: "Permissions"
            hint: "it works unattended"
            Combo {
                Layout.fillWidth: true
                model: dlg.modes
                iconName: "shield"
                popupWidth: 300
                labelFn: (v) => v === "" ? "Default" : Theme.permissionModeLabel(v)
                hintFn: (v) => v === "" ? "App default for this kind of agent" : Theme.permissionModeHint(v) + "  ·  " + v
                tintFn: (v) => v === "" ? Theme.textFaint : Theme.permissionModeColor(v)
                currentIndex: Math.max(0, dlg.modes.indexOf(dlg.permissionMode))
                onActivated: (i) => {
                    dlg.permissionMode = dlg.modes[i]
                    currentIndex = Qt.binding(() => Math.max(0, dlg.modes.indexOf(dlg.permissionMode)))
                }
            }
        }
        FormRow {
            Layout.preferredWidth: 2
            label: "Turn cap"
            hint: "stops after"
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 32
                radius: Theme.r2
                color: Theme.surfaceRaised
                border.color: Theme.border
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 2
                    spacing: 0
                    IconBtn {
                        boxSize: 28
                        iconName: "minus"
                        enabled: dlg.maxTurns > 5
                        onClicked: dlg.maxTurns = Math.max(5, dlg.maxTurns - 5)
                    }
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: dlg.maxTurns + " turns"
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                    IconBtn {
                        boxSize: 28
                        iconName: "plus"
                        enabled: dlg.maxTurns < 500
                        onClicked: dlg.maxTurns = Math.min(500, dlg.maxTurns + 5)
                    }
                }
            }
        }
    }

    // ---- parallel blocks --------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: parCol.implicitHeight + 20
        radius: Theme.r3
        color: dlg.parallel ? Theme.alpha(Theme.accent, 0.06) : Theme.surfaceRaised
        border.color: dlg.parallel ? Theme.alpha(Theme.accent, 0.35) : Theme.border
        ColumnLayout {
            id: parCol
            x: 12
            y: 10
            width: parent.width - 24
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 2; name: "split"; size: 15; color: dlg.parallel ? Theme.accent : Theme.textMuted }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 3
                    Text { text: "Parallel blocks"; color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                    Text {
                        Layout.fillWidth: true
                        text: "The agent leads instead of doing every todo itself. It plans todos in blocks; each todo runs in a fresh agent, the todos "
                              + "in a block run at the same time, and every block waits for the ones before it. The lead briefs each worker (files "
                              + "attached, shared context cached once) so they don't each re-read the codebase."
                        color: Theme.textMuted
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.15
                    }
                }
                Toggle {
                    Layout.alignment: Qt.AlignTop
                    checked: dlg.parallel
                    onToggled: dlg.parallel = checked
                }
            }
            RowLayout {
                visible: dlg.parallel
                Layout.fillWidth: true
                spacing: 12
                FormRow {
                    Layout.preferredWidth: 3
                    label: "Workers"
                    Segmented {
                        Layout.fillWidth: true
                        options: [
                            { value: "", label: "Same as lead" },
                            { value: "claude", label: "Claude Code", tint: Theme.cc, enabled: App.claudeAvailable },
                            { value: "cmd", label: "Command Code", tint: Theme.cmd, enabled: App.cmdAvailable },
                            { value: "codex", label: "Codex", tint: Theme.codex, enabled: App.codexAvailable },
                            { value: "opencode", label: "OpenCode", tint: Theme.opencode, enabled: App.opencodeAvailable }
                        ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", tint: Theme.ollama }] : [])
                        value: dlg.workerEngine
                        onActivated: (v) => { if (v !== dlg.workerEngine) { dlg.workerEngine = v; dlg.workerModel = "" } }
                    }
                }
                FormRow {
                    Layout.preferredWidth: 2
                    label: "At once"
                    hint: "max workers"
                    Segmented {
                        Layout.fillWidth: true
                        options: [2, 3, 4, 6].map(n => ({ value: n, label: String(n) }))
                        value: dlg.maxParallel
                        onActivated: (v) => dlg.maxParallel = v
                    }
                }
            }
            FormRow {
                visible: dlg.parallel && dlg.workerEngine !== ""
                Layout.fillWidth: true
                label: "Worker model"
                hint: "a cheaper tier is often enough for well-briefed todos"
                ModelChoice {
                    Layout.fillWidth: true
                    engine: dlg.effWorkerEngine
                    model: dlg.workerModel
                    onEdited: (m) => dlg.workerModel = m
                }
            }
        }
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: howRow.implicitHeight + 18
        radius: Theme.r2
        color: Theme.alpha("#38bdf8", 0.05)
        border.color: Theme.alpha("#38bdf8", 0.2)
        RowLayout {
            id: howRow
            x: 10
            y: 9
            width: parent.width - 20
            spacing: 8
            Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "info"; size: 14; color: "#38bdf8" }
            Text {
                Layout.fillWidth: true
                text: dlg.parallel
                      ? "It stops when the lead calls goal_complete or pauses itself, or at the turn cap (the lead's turns count; workers don't). You can pause, add todos or raise the cap any time."
                      : "It stops when the agent calls goal_complete or pauses itself, when there's no todo progress for 3 turns, or at the turn cap. You can pause, add todos or raise the cap any time."
                color: Theme.textSecondary
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
    }

    footerLeft: [
        Row {
            spacing: 6
            Kbd { keys: "Ctrl+Enter"; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "to start"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: "target"
            text: "Start goal"
            enabled: dlg.canStart
            busyIndicator: dlg.starting
            tipText: dlg.engineOk ? "" : Theme.engineName(dlg.effEngine) + " is not installed"
            onClicked: dlg.start()
        }
    ]
}
