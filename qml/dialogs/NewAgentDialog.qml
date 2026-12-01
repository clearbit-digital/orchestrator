import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

ModalDialog {
    id: dlg
    title: "New agent"
    subtitle: "Start a coding agent in a working directory. Orchestrators can spawn and coordinate their own workers."
    iconName: "plus"
    width: 640
    height: Math.min(implicitHeight, fitHeight)
    bodySpacing: 16

    property string engine: "claude"
    property string role: "standalone"
    property string effort: ""
    property var caps: ({})          // this agent's own MCP / skill choice (CapabilityPicker); {} = from expert / project / Settings
    property bool capsOpen: false
    property bool creating: false
    property string account: ""      // Claude account it stays on ("" = automatic; several accounts only)
    // A dismissed dialog is still a draft. Keep it for this project until launch.
    property var draft: null
    property string draftContext: ""
    property bool launched: false

    function contextFor(path) { return App.workspace.projectFor(path) || path }
    function restoreDraft() {
        const d = draft
        dirCombo.editText = d.cwd
        applyProjectDefaults()
        engine = d.engine
        role = d.role
        modelCombo.editText = d.model
        effort = d.effort
        modeCombo.currentIndex = Math.max(0, modes.indexOf(d.mode))
        nameField.text = d.name
        promptArea.text = d.prompt
        expertId = d.expertId
        isoToggle.checked = d.worktree
        caps = d.caps
        capsOpen = d.capsOpen
        wfPicker.workflowId = d.workflowId
        policyEditor.policy = d.policy
        policyEditor.confirmSpawns = d.confirmSpawns
        account = d.account
    }
    onAboutToHide: {
        draft = launched ? null : {
            cwd: dirCombo.editText, engine: engine, role: role,
            model: modelCombo.editText, effort: effort,
            mode: modes[modeCombo.currentIndex] || "",
            name: nameField.text, prompt: promptArea.text, expertId: expertId,
            worktree: isoToggle.checked, caps: caps, capsOpen: capsOpen,
            workflowId: wfPicker.workflowId, policy: policyEditor.policy,
            confirmSpawns: policyEditor.confirmSpawns,
            account: account
        }
    }
    Connections {
        target: Store
        function onCurrentProjectChanged() { dlg.draft = null }
    }
    // Expert preset (Library → Experts): its preprompt, skills and worktree isolation. It runs on whichever
    // engine and model are picked below.
    property string expertId: ""
    readonly property var experts: App.workspace.experts
    readonly property var expertChoices: [""].concat(experts.map(e => e.id)).concat(["__new__"])
    readonly property var expert: {
        for (const e of experts) if (e.id === expertId) return e
        return null
    }

    readonly property bool claudeOk: App.claudeAvailable
    readonly property bool cmdOk: App.cmdAvailable
    readonly property bool cursorOk: App.cursorAvailable
    readonly property bool codexOk: App.codexAvailable
    readonly property bool opencodeOk: App.opencodeAvailable
    readonly property bool ollamaOk: App.ollamaAvailable
    readonly property bool engineOk: App.engineAvailable(engine)
    readonly property bool canOrchestrate: true
    readonly property string cwdPath: expand(dirCombo.editText.trim())
    readonly property bool cwdOk: cwdPath !== "" && App.directoryExists(cwdPath)
    // basebox: agents run only in a project box; the folder needs one first (NewBoxDialog).
    readonly property string boxId: (App.boxes.boxes, App.boxes.enabled && projectRoot !== "" ? App.boxes.boxFor(projectRoot) : "")
    readonly property bool boxOk: !App.boxes.enabled || boxId !== ""
    readonly property bool canCreate: engineOk && cwdOk && boxOk && !creating
    readonly property var modes: App.permissionModesFor(engine)
    readonly property var effortLevels: App.effortLevels(engine, modelCombo.editText.trim())
    // Per-project defaults (Project context → Defaults for new agents) for the chosen directory.
    readonly property string projectRoot: cwdOk ? App.workspace.projectFor(cwdPath) : ""
    readonly property var projectDefaults: (App.workspace.projects, projectRoot !== "" ? (App.workspace.projectDefaults(projectRoot) || ({})) : ({}))
    property string appliedProject: ""
    property bool applyingDefaults: false
    // The saved project default for the picked engine (what new agents here start with when nothing else is chosen).
    readonly property bool pdApplies: projectRoot !== "" && projectDefaults.engine === engine
    readonly property string defModel: pdApplies ? (projectDefaults.model || "") : ""
    readonly property string defEffort: pdApplies ? (projectDefaults.effort || "") : ""
    readonly property string pickedModel: modelCombo.editText.trim()

    function expand(p) { return p.startsWith("~") ? App.homePath() + p.substring(1) : p }
    function syncMode() {
        const pd = projectDefaults
        const def = pd.engine === engine && pd.permissionMode && role !== "orchestrator" ? pd.permissionMode
                  : App.defaultPermissionMode(engine, role)
        modeCombo.currentIndex = Math.max(0, modes.indexOf(def))
    }
    function applyProjectDefaults() {
        if (projectRoot === appliedProject) return
        appliedProject = projectRoot
        const pd = projectDefaults
        if (!pd.engine || !App.engineAvailable(pd.engine)) return
        applyingDefaults = true
        engine = pd.engine
        modelCombo.currentIndex = 0
        modelCombo.editText = pd.model || ""
        effort = pd.effort || ""
        syncMode()
        applyingDefaults = false
    }

    function applyExpert(id) {
        expertId = id
        if (expert) isoToggle.checked = expert.isolation === "worktree"
    }

    onEngineChanged: {
        if (!canOrchestrate && role === "orchestrator") role = "standalone"
        if (applyingDefaults) return
        syncMode(); modelCombo.currentIndex = 0; modelCombo.editText = ""; effort = ""
    }
    onRoleChanged: syncMode()
    onProjectRootChanged: if (opened) applyProjectDefaults()
    onEffortLevelsChanged: if (effort !== "" && effortLevels.indexOf(effort) < 0) effort = ""

    onAboutToShow: {
        launched = false
        account = ""
        const context = contextFor(expand(Store.pendingCwd !== "" ? Store.pendingCwd : App.defaultCwd))
        if (draftContext !== context) draft = null
        draftContext = context
        const hasPrefill = Store.pendingRole !== "" || Store.pendingWorkflowId !== ""
                        || Store.pendingEngine !== "" || Store.pendingExpertId !== ""
        creating = false
        // Starts as the last agent launched from here (engine and role), if that engine is still usable.
        const lastEngine = String(App.setting("newAgent/engine", ""))
        const lastRole = String(App.setting("newAgent/role", "standalone"))
        engine = lastEngine !== "" && App.engineAvailable(lastEngine) ? lastEngine
               : claudeOk || (!cmdOk && !cursorOk && !codexOk && !opencodeOk) ? "claude" : cmdOk ? "cmd" : cursorOk ? "cursor" : codexOk ? "codex" : "opencode"
        const wantRole = Store.pendingRole !== "" ? Store.pendingRole : lastRole
        role = wantRole === "orchestrator" && canOrchestrate ? "orchestrator" : "standalone"
        wfPicker.workflowId = Store.pendingWorkflowId
        Store.pendingRole = ""
        Store.pendingWorkflowId = ""
        policyEditor.policy = ({})
        isoToggle.checked = false
        expertId = ""
        effort = ""
        caps = ({})
        capsOpen = false
        nameField.text = ""
        promptArea.text = ""
        const recents = App.recentDirectories()
        dirCombo.model = recents.length > 0 ? recents : [App.defaultCwd]
        dirCombo.editText = App.shortenPath(Store.pendingCwd !== "" ? Store.pendingCwd : App.defaultCwd)
        Store.pendingCwd = ""
        modelCombo.currentIndex = 0
        modelCombo.editText = ""
        appliedProject = "-"
        applyProjectDefaults()
        if (Store.pendingEngine !== "" && App.engineAvailable(Store.pendingEngine)) {
            engine = Store.pendingEngine
            modelCombo.editText = Store.pendingModel
        }
        Store.pendingEngine = ""
        Store.pendingModel = ""
        syncMode()
        if (Store.pendingExpertId !== "") applyExpert(Store.pendingExpertId)
        Store.pendingExpertId = ""
        if (draft && !hasPrefill) restoreDraft()
    }
    onOpened: { formFlick.contentY = 0; promptArea.area.forceActiveFocus() }

    function create() {
        if (!canCreate) return
        creating = true
        const a = App.createAgent({
            engine: engine,
            role: role,
            name: nameField.text.trim(),
            cwd: cwdPath,
            model: modelCombo.editText.trim(),
            effort: effort,
            permissionMode: modes[modeCombo.currentIndex] || "",
            prompt: promptArea.text.trim(),
            workflowId: role === "orchestrator" ? wfPicker.workflowId : "",
            workerPolicy: role === "orchestrator" ? policyEditor.policy : ({}),
            confirmSpawns: role === "orchestrator" ? policyEditor.confirmSpawns : false,
            isolation: isoToggle.isolation,
            expertId: expertId,
            capabilities: caps,
            claudeAccount: engine === "claude" ? account : ""
        })
        creating = false
        if (a) {
            launched = true
            draft = null
            App.setSetting("newAgent/engine", engine)
            App.setSetting("newAgent/role", role)
            Store.openAgent(a)
            close()
        }
    }

    Shortcut {
        enabled: dlg.opened
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        onActivated: dlg.create()
    }

    FolderDialog {
        id: folderDialog
        title: "Choose working directory"
        currentFolder: Ui.fileUrl(dlg.cwdOk ? dlg.cwdPath : App.homePath())
        onAccepted: {
            const p = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
            dirCombo.editText = App.shortenPath(p)
        }
    }

    Flickable {
        id: formFlick
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.leftMargin: -4
        Layout.rightMargin: -4
        Layout.preferredHeight: form.implicitHeight + 8
        contentHeight: form.implicitHeight + 8
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}

        ColumnLayout {
            id: form
            x: 4
            y: 4
            width: formFlick.width - 8
            spacing: 16

            // ---- engine ------------------------------------------------------------
            GridLayout {
                id: engineGrid
                // Ollama only once it is there (Claude Code on a local model): six cards go in rows of three.
                readonly property var cards: [
                    { engine: "claude", ok: dlg.claudeOk, version: App.claudeVersion },
                    { engine: "cmd", ok: dlg.cmdOk, version: App.cmdVersion },
                    { engine: "cursor", ok: dlg.cursorOk, version: App.cursorVersion },
                    { engine: "codex", ok: dlg.codexOk, version: App.codexVersion },
                    { engine: "opencode", ok: dlg.opencodeOk, version: App.opencodeVersion }
                ].concat(dlg.ollamaOk ? [{ engine: "ollama", ok: true, version: "" }] : [])
                Layout.fillWidth: true
                columns: cards.length > 4 ? 3 : 4
                columnSpacing: 10
                rowSpacing: 10
                Repeater {
                    model: engineGrid.cards
                    delegate: Rectangle {
                        id: ec
                        required property var modelData
                        readonly property bool selected: dlg.engine === modelData.engine
                        readonly property color tint: Theme.engineColor(modelData.engine)
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        implicitHeight: 58
                        radius: Theme.r4
                        opacity: modelData.ok ? 1 : 0.5
                        color: selected ? Theme.alpha(tint, 0.08) : ecMa.containsMouse ? Theme.surfaceHover : Theme.surfaceRaised
                        border.color: selected ? Theme.alpha(tint, 0.65) : ecMa.containsMouse ? Theme.borderStrong : Theme.border
                        border.width: selected ? 1.5 : 1
                        Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
                        MouseArea {
                            id: ecMa
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: ec.modelData.ok
                            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ForbiddenCursor
                            onClicked: dlg.engine = ec.modelData.engine
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 10
                            EngineMark { engine: ec.modelData.engine; size: 30 }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    text: Theme.engineName(ec.modelData.engine)
                                    color: Theme.text
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    text: !ec.modelData.ok ? "Not installed" : ec.modelData.version ? "v" + ec.modelData.version
                                          : ec.modelData.engine === "ollama" ? "Local models" : "Available"
                                    color: ec.modelData.ok ? Theme.textMuted : Theme.danger
                                    font.pixelSize: 12
                                    font.family: ec.modelData.ok && ec.modelData.version ? Theme.fontMono : Theme.fontSans
                                }
                            }
                            Rectangle {
                                implicitWidth: 16; implicitHeight: 16; radius: Theme.rad(8)
                                color: ec.selected ? ec.tint : "transparent"
                                border.color: ec.selected ? ec.tint : Theme.borderStrong
                                border.width: 1.5
                                Icon { anchors.centerIn: parent; visible: ec.selected; name: "check"; size: 11; color: "#111" }
                            }
                        }
                    }
                }
            }

            // ---- role -----------------------------------------------------------------
            FormRow {
                label: "Role"
                hint: dlg.role === "orchestrator" ? "Splits work across workers it spawns" : "A single agent working on its own"
                Segmented {
                    Layout.fillWidth: true
                    options: [
                        { value: "standalone", label: "Standalone", icon: "bot" },
                        { value: "orchestrator", label: "Orchestrator", icon: "network", tint: Theme.orch, enabled: dlg.canOrchestrate }
                    ]
                    value: dlg.role
                    onActivated: (v) => dlg.role = v
                }
            }

            // ---- expert ---------------------------------------------------------------
            FormRow {
                label: "Expert"
                hint: !dlg.expert ? "optional — a preset with its own preprompt and skills"
                      : (dlg.expert.skills || []).length > 0 ? "preprompt + " + Fmt.plural(dlg.expert.skills.length, "skill") + " · on the engine and model below"
                      : "its preprompt · on the engine and model below"
                Combo {
                    id: expertCombo
                    Layout.fillWidth: true
                    iconName: "graduation-cap"
                    model: dlg.expertChoices
                    popupWidth: 420
                    labelFn: (v) => {
                        if (v === "") return "No expert"
                        if (v === "__new__") return "Create expert…"
                        for (const e of dlg.experts) if (e.id === v) return e.name
                        return "Missing expert"
                    }
                    hintFn: (v) => {
                        if (v === "") return "Just the engine, model and permissions you pick"
                        if (v === "__new__") return "Opens the Experts page"
                        for (const e of dlg.experts) if (e.id === v)
                            return ((e.skills || []).length ? Fmt.plural(e.skills.length, "skill") : "No skills")
                                   + (e.description ? " · " + e.description : "")
                        return ""
                    }
                    tintFn: (v) => {
                        if (v === "") return Theme.textFaint
                        if (v === "__new__") return "#e879c6"
                        for (const e of dlg.experts) if (e.id === v) return "#e879c6"
                        return Theme.warning
                    }
                    currentIndex: Math.max(0, dlg.expertChoices.indexOf(dlg.expertId))
                    onActivated: (i) => {
                        const v = dlg.expertChoices[i]
                        if (v === "__new__") {
                            dlg.close()
                            Store.openExperts()
                            return
                        }
                        dlg.applyExpert(v)
                        currentIndex = Qt.binding(() => Math.max(0, dlg.expertChoices.indexOf(dlg.expertId)))
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                FormRow {
                    Layout.preferredWidth: 1
                    label: "Name"
                    hint: "optional"
                    Field {
                        id: nameField
                        Layout.fillWidth: true
                        placeholderText: dlg.expert ? dlg.expert.name
                                         : dlg.role === "orchestrator" ? "orchestrator" : (Ui.fileName(dlg.cwdPath) || "agent")
                    }
                }
                FormRow {
                    Layout.preferredWidth: 1
                    label: "Model"
                    hint: dlg.projectRoot === "" ? "" : "default: " + (dlg.defModel === "" ? "engine's" : dlg.defModel)
                    Combo {
                        id: modelCombo
                        Layout.fillWidth: true
                        editable: true
                        searchable: true
                        mono: true
                        readonly property var favs: (Store.favRev, App.favouriteModels(dlg.engine))
                        // cursorVersion: re-read once Cursor's model list has loaded (enginesChanged)
                        model: (App.cursorVersion, [""].concat(favs).concat(App.modelsFor(dlg.engine).filter(m => m !== "" && favs.indexOf(m) < 0)))
                        labelFn: (v) => v === "" ? "Default" : v
                        hintFn: (v) => v === "" ? (dlg.engine === "ollama" ? "First pulled model" : "Engine default")
                                                   : [favs.indexOf(v) >= 0 ? "★ Favourite" : "", App.isFreeModel(dlg.engine, v) ? "Free" : ""].filter(x => x !== "").join("  ·  ")
                        placeholder: "Default model"
                    }
                    Badge {
                        visible: modelCombo.editText.trim() !== "" && App.isFreeModel(dlg.engine, modelCombo.editText.trim())
                        text: "Free"
                        tint: Theme.success
                    }
                    Btn {
                        visible: dlg.projectRoot !== "" && !(dlg.pdApplies && dlg.pickedModel === dlg.defModel)
                        small: true
                        variant: "ghost"
                        iconName: "pin"
                        text: "Make default for " + Store.projectNameFor(dlg.projectRoot)
                        onClicked: Store.makeProjectDefault(dlg.projectRoot, dlg.engine, { model: dlg.pickedModel })
                    }
                }
            }

            FormRow {
                label: "Working directory"
                hint: (dlg.projectDefaults.engine || "") !== "" ? "project defaults: " + Theme.engineName(dlg.projectDefaults.engine)
                                                                  + (dlg.projectDefaults.model ? " · " + dlg.projectDefaults.model : "") : ""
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
            visible: App.boxes.enabled && dlg.cwdOk
            label: "Box"
            hint: dlg.boxId !== "" ? "sealed: no network but the hosts you allow it" : ""
            error: dlg.boxId === "" ? "No basebox box has this folder yet: agents run only in boxes" : ""
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Badge {
                    visible: dlg.boxId !== ""
                    text: dlg.boxId
                    iconName: "package"
                    mono: true
                }
                Btn {
                    visible: dlg.boxId === ""
                    iconName: "package"
                    text: "Create a box…"
                    onClicked: Store.boxRequested(dlg.projectRoot)
                }
                Item { Layout.fillWidth: true }
            }
        }

        IsolationToggle {
            id: isoToggle
            Layout.fillWidth: true
            cwd: dirCombo.editText
            agentName: nameField.text.trim() || nameField.placeholderText
            note: dlg.role === "orchestrator" ? "Applies to the orchestrator itself; a workflow can ask for worktrees per worker." : ""
        }

        FormRow {
            visible: dlg.role === "orchestrator"
            label: "Workflow"
            hint: "optional — how the team should split and verify work"
            WorkflowPicker {
                id: wfPicker
                Layout.fillWidth: true
                onManageRequested: { dlg.close(); Store.openWorkflows() }
            }
        }

        FormRow {
            visible: dlg.role === "orchestrator"
            label: "Workers"
            hint: "which engines and models it may spawn"
            WorkerPolicyEditor {
                id: policyEditor
                Layout.fillWidth: true
                compact: true
            }
        }

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                FormRow {
                    Layout.preferredWidth: 1
                    label: "Permissions"
                    error: dlg.modes[modeCombo.currentIndex] === "auto" && !App.supportsAutoMode(dlg.engine, modelCombo.editText.trim())
                           ? "Auto isn't available for this model" : ""
                    Combo {
                        id: modeCombo
                        Layout.fillWidth: true
                        model: dlg.modes
                        labelFn: (v) => Theme.permissionModeLabel(v)
                        hintFn: (v) => Theme.permissionModeHint(v) + "  ·  " + v
                        tintFn: (v) => Theme.permissionModeColor(v)
                        iconName: "shield"
                        popupWidth: 300
                    }
                }
                FormRow {
                    // Only the levels this model supports; hidden when it has no effort setting.
                    visible: dlg.effortLevels.length > 0
                    Layout.preferredWidth: 1
                    label: "Effort"
                    hint: dlg.projectRoot === "" ? "optional"
                          : "default: " + (dlg.defEffort === "" ? "auto" : Theme.effortLabel(dlg.defEffort).toLowerCase())
                    Combo {
                        Layout.fillWidth: true
                        model: [""].concat(dlg.effortLevels)
                        currentIndex: Math.max(0, model.indexOf(dlg.effort))
                        labelFn: (v) => v === "" ? "Auto (" + Theme.effortLabel(App.defaultEffort(dlg.engine, modelCombo.editText.trim())).toLowerCase() + ")"
                                                 : Theme.effortLabel(v)
                        iconName: "gauge"
                        onActivated: (i) => dlg.effort = model[i]
                    }
                    Btn {
                        visible: dlg.projectRoot !== "" && dlg.effort !== dlg.defEffort
                        small: true
                        variant: "ghost"
                        iconName: "pin"
                        text: "Make default"
                        onClicked: Store.makeProjectDefault(dlg.projectRoot, dlg.engine, { effort: dlg.effort })
                    }
                }
            }

            FormRow {
                // Several Claude accounts (Settings → Logins): automatic, or kept on one
                visible: dlg.engine === "claude" && Store.multiClaude
                label: "Claude account"
                hint: dlg.account === "" ? (dlg.role === "orchestrator" ? "workers go where usage would otherwise go unused" : "the one in use; moves on at its limit")
                      : dlg.role === "orchestrator" ? "it and its workers stay on it, even when limited" : "stays on it, even when limited"
                Combo {
                    Layout.fillWidth: true
                    readonly property var accounts: App.claudeAccounts.accounts
                    model: [""].concat(accounts.map(a => a.id))
                    currentIndex: Math.max(0, model.indexOf(dlg.account))
                    labelFn: (v) => v === "" ? "Automatic (" + App.claudeAccounts.activeName + ")" : Store.claudeAccountName(v)
                    hintFn: (v) => v === "" ? "" : Store.claudeAccountUsageText(Store.claudeAccount(v))
                    tintFn: (v) => { const a = Store.claudeAccount(v); return a && a.limited ? Theme.warning : Theme.textMuted }
                    iconName: dlg.account === "" ? "user" : "pin"
                    popupWidth: 320
                    onActivated: (i) => dlg.account = model[i]
                }
            }

            // ---- MCP servers and skills ------------------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        text: "MCP servers & skills"
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        font.weight: Font.Medium
                    }
                    Text {
                        Layout.fillWidth: true
                        text: (dlg.caps.mcp !== undefined || dlg.caps.skills !== undefined) ? "custom for this agent"
                              : dlg.expert ? "none unless the expert, project or Settings give some" : "none unless the project or Settings give some"
                        color: Theme.textFaint
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Btn {
                        small: true
                        variant: "ghost"
                        iconName: dlg.capsOpen ? "chevron-up" : "chevron-down"
                        text: dlg.capsOpen ? "Hide" : "Choose…"
                        onClicked: dlg.capsOpen = !dlg.capsOpen
                    }
                }
                CapabilityPicker {
                    visible: dlg.capsOpen
                    Layout.fillWidth: true
                    cwd: dlg.cwdOk ? dlg.cwdPath : ""
                    engine: dlg.engine
                    value: dlg.caps
                    onEdited: (v) => dlg.caps = v
                }
            }

            FormRow {
                label: dlg.role === "orchestrator" ? "Mission" : "First prompt"
                hint: "optional — leave empty to start idle"
                AreaField {
                    id: promptArea
                    Layout.fillWidth: true
                    minHeight: 96
                    maxHeight: 180
                    placeholderText: dlg.role === "orchestrator"
                        ? "Describe the overall goal. The orchestrator will plan, spawn workers and keep them in sync…"
                        : "What should this agent work on?"
                    onSubmitted: dlg.create()
                }
            }
        }
    }

    footerLeft: [
        Row {
            spacing: 6
            Kbd { keys: "Ctrl+Enter"; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "to create"; color: Theme.textFaint; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter }
        }
    ]
    footerItems: [
        Btn { text: "Cancel"; variant: "ghost"; onClicked: dlg.close() },
        Btn {
            variant: "primary"
            iconName: dlg.role === "orchestrator" ? "network" : "play"
            text: dlg.role === "orchestrator" ? "Start orchestrator" : "Start agent"
            enabled: dlg.canCreate
            busyIndicator: dlg.creating
            onClicked: dlg.create()
        }
    ]
}
