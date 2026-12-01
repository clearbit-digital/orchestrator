import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Orchestrator

ModalDialog {
    id: dlg
    title: "Settings"
    iconName: "settings"
    iconTint: Theme.textSecondary
    // twelve tabs; on a narrow or zoomed window the dialog shrinks to fit and the tab bar scrolls
    width: Math.max(560, Math.min(1100, logicalWidth - 48))
    height: Math.min(640, fitHeight)
    bodySpacing: 14

    readonly property real logicalWidth: (parent ? parent.width : 1100) / Store.uiScale

    property string tab: "general"
    property string apiKeyError: ""
    property string accountError: ""
    property int rev: 0
    property var caps: ({})   // the app-wide MCP / skill selection (Capabilities)

    function expand(p) { return p.startsWith("~") ? App.homePath() + p.substring(1) : p }

    onAboutToShow: {
        rev++
        caps = App.defaultCapabilities()
        tab = Store.settingsTab
        Store.settingsTab = "general"
        cwdField.text = App.shortenPath(App.defaultCwd)
    }

    FolderDialog {
        id: folderDialog
        title: "Default working directory"
        currentFolder: Ui.fileUrl(App.defaultCwd)
        onAccepted: {
            const p = decodeURIComponent(selectedFolder.toString().replace(/^file:\/\//, ""))
            cwdField.text = App.shortenPath(p)
            App.defaultCwd = p
        }
    }

    component SettingRow: RowLayout {
        id: sr
        property string label
        property string hint: ""
        default property alias control: holder.data
        Layout.fillWidth: true
        spacing: 16
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text { text: sr.label; color: Theme.text; font.pixelSize: 13; font.weight: Font.Medium }
            Text {
                visible: sr.hint !== ""
                Layout.fillWidth: true
                text: sr.hint
                color: Theme.textFaint
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }
        RowLayout { id: holder; spacing: 8 }
    }

    // The tab bar scrolls sideways when the dialog is too narrow for all twelve tabs, so none is lost.
    Flickable {
        id: tabFlick
        Layout.fillWidth: true
        implicitHeight: tabs.implicitHeight
        height: implicitHeight
        contentWidth: tabs.width
        contentHeight: tabs.height
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        flickableDirection: Flickable.HorizontalFlick
        ScrollBar.horizontal: AppScrollBar { policy: ScrollBar.AsNeeded }

        Segmented {
            id: tabs
            stretch: false   // natural widths: stretching would loop with the implicit width below
            segmentPadding: 12
            width: Math.max(tabFlick.width, implicitWidth)
            options: [
                { value: "general", label: "General", icon: "sliders" },
                { value: "appearance", label: "Appearance", icon: "eye" },
                { value: "models", label: "Models", icon: "sparkles" },
                { value: "codeindex", label: "Code index", icon: "code-graph" },
                { value: "access", label: "Tools", icon: "plug" },
                { value: "approvals", label: "Approvals", icon: "shield-check" },
                { value: "permissions", label: "Permissions", icon: "shield" },
                { value: "logins", label: "Logins", icon: "user" },
                { value: "boxes", label: "Boxes", icon: "package" },
                { value: "engines", label: "Engines", icon: "cpu" },
                { value: "phone", label: "Phone", icon: "smartphone" },
                { value: "keys", label: "Shortcuts", icon: "keyboard" }
            ]
            value: dlg.tab
            onActivated: (v) => dlg.tab = v
        }
    }

    StackLayout {
        Layout.fillWidth: true
        Layout.fillHeight: true
        Layout.minimumHeight: 0   // the tallest tab's minimum must not push the body past the dialog
        Layout.preferredHeight: 0
        clip: true
        currentIndex: ["general", "appearance", "models", "codeindex", "access", "approvals", "permissions", "logins", "boxes", "engines", "phone", "keys"].indexOf(dlg.tab)

        // ---- general (scrolls: more rows than the dialog is tall) -----------------
        Flickable {
            clip: true
            contentHeight: generalCol.implicitHeight + 8
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            ColumnLayout {
                id: generalCol
                width: parent.width - 12
                spacing: 18
                FormRow {
                    label: "Default working directory"
                    error: App.directoryExists(dlg.expand(cwdField.text.trim())) ? "" : "Directory not found"
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Field {
                            id: cwdField
                            Layout.fillWidth: true
                            mono: true
                            iconName: "folder"
                            onEditingFinished: {
                                const p = dlg.expand(text.trim())
                                if (App.directoryExists(p)) App.defaultCwd = p
                            }
                        }
                        Btn { iconName: "folder-open"; text: "Browse…"; onClicked: folderDialog.open() }
                    }
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
                SettingRow {
                    label: "Interface scale"
                    hint: "Zoom everything. Ctrl + / Ctrl − to adjust, Ctrl 0 to reset."
                    Segmented {
                        stretch: false
                        options: [0.8, 0.9, 1.0, 1.1, 1.25, 1.5].map(z => ({ value: z, label: Math.round(z * 100) + "%" }))
                        value: Store.uiScale
                        onActivated: (v) => Store.setZoom(v)
                    }
                }
                SettingRow {
                    label: "AI titles"
                    hint: "Give each agent a short generated title describing what it's working on."
                    Toggle {
                        checked: App.aiTitles
                        onToggled: App.aiTitles = checked
                    }
                }
                SettingRow {
                    label: "Show inspector"
                    hint: "Team, comms and session details next to the conversation."
                    Toggle {
                        checked: Store.inspectorVisible
                        onToggled: { Store.inspectorVisible = checked; App.setSetting("ui/inspector", checked) }
                    }
                }
                SettingRow {
                    label: "Notifications"
                    hint: "Toasts when agents finish, ask for permission or hit an error."
                    Toggle {
                        checked: Store.toastsEnabled
                        onToggled: { Store.toastsEnabled = checked; App.setSetting("ui/toasts", checked) }
                    }
                }
                SettingRow {
                    label: "Desktop notifications"
                    hint: "When the app is in the background: permission requests, questions, errors and finished work."
                    Toggle {
                        checked: (App.settingsRev, App.setting("notifications/desktop", true))
                        onToggled: App.setSetting("notifications/desktop", checked)
                    }
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
                SettingRow {
                    label: "When closing the window"
                    hint: "Keep the server and your agents running in the background, quit everything, or ask each time."
                    Combo {
                        readonly property var choices: ["ask", "keep", "quit"]
                        implicitWidth: 190
                        model: choices
                        labelFn: (v) => v === "keep" ? "Keep agents running" : v === "quit" ? "Quit Orchestrator" : "Ask"
                        currentIndex: (App.settingsRev, Math.max(0, choices.indexOf(String(App.setting("ui/closeAction", "ask")))))
                        onActivated: (i) => App.setSetting("ui/closeAction", choices[i])
                    }
                }
                SettingRow {
                    label: "Resume agents on start"
                    hint: "When the app opens, resume the agents from last time right away instead of waiting for \"Resume all\"."
                    Toggle {
                        checked: (App.settingsRev, App.setting("session/autoResume", false))
                        onToggled: App.setSetting("session/autoResume", checked)
                    }
                }
                SettingRow {
                    label: "Lower priority at the 5-hour limit"
                    hint: "When Claude's 5-hour limit is reached, carry on at lower priority (Claude Code's /low-priority: uses your weekly limit; some plans only). Without spare capacity, agents try again every 10 minutes. Either way, they carry on when the limit resets."
                    Toggle {
                        checked: (App.settingsRev, App.setting("claude/autoLowPriority", true))
                        onToggled: App.setSetting("claude/autoLowPriority", checked)
                    }
                }
                SettingRow {
                    label: "Clean up after merging"
                    hint: "Remove an agent's orch/* branch and worktree once it's merged (unless an agent is still working there)."
                    Toggle {
                        checked: (App.settingsRev, App.setting("worktrees/autoCleanup", true))
                        onToggled: App.setSetting("worktrees/autoCleanup", checked)
                    }
                }
                SettingRow {
                    label: "Check Command Code usage"
                    hint: "Every 30 minutes, read /usage in a hidden Command Code session. No prompts or model calls."
                    Toggle {
                        checked: (App.settingsRev, App.setting("cmdUsage/autoRefresh", true))
                        onToggled: App.setSetting("cmdUsage/autoRefresh", checked)
                    }
                }
                SettingRow {
                    label: "Check Cursor Agent usage"
                    hint: "Every 30 minutes, read your Cursor plan usage. No prompts or model calls."
                    Toggle {
                        checked: (App.settingsRev, App.setting("cursorUsage/autoRefresh", true))
                        onToggled: App.setSetting("cursorUsage/autoRefresh", checked)
                    }
                }
                SettingRow {
                    label: "Daily spend alert (USD, 0 = off)"
                    hint: "One notification a day, and a banner on Mission Control, once today's spend reaches this. Agents are never stopped."
                    Field {
                        implicitWidth: 120
                        mono: true
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        validator: DoubleValidator { bottom: 0; decimals: 2; notation: DoubleValidator.StandardNotation }
                        text: String((App.settingsRev, Number(App.setting("budget/dailyAlertUsd", 0))))
                        onEditingFinished: App.setSetting("budget/dailyAlertUsd", Math.max(0, Number(text.replace(",", ".")) || 0))
                    }
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
                SettingRow {
                    label: "Workers per orchestrator"
                    hint: "How many workers one orchestrator may have running at once. Protects against a runaway (or prompt-injected) orchestrator."
                    Segmented {
                        stretch: false
                        options: [4, 8, 12, 20, 0].map(n => ({ value: n, label: n === 0 ? "No limit" : String(n) }))
                        value: (App.settingsRev, Number(App.setting("orchestrator/maxLiveWorkers", 12)))  // settings come back as strings after a restart
                        onActivated: (v) => App.setSetting("orchestrator/maxLiveWorkers", v)
                    }
                }
                SettingRow {
                    label: "Running agents in total"
                    hint: "Orchestrators can't start workers beyond this many running agents."
                    Segmented {
                        stretch: false
                        options: [16, 32, 64, 0].map(n => ({ value: n, label: n === 0 ? "No limit" : String(n) }))
                        value: (App.settingsRev, Number(App.setting("agents/maxLive", 32)))
                        onActivated: (v) => App.setSetting("agents/maxLive", v)
                    }
                }
                SettingRow {
                    label: "Workers outside the project"
                    hint: "Let orchestrators start workers in any directory. Off: only in their project, its product's subprojects and your other projects."
                    Toggle {
                        checked: (App.settingsRev, App.setting("orchestrator/workerCwdScope", "project") === "any")
                        onToggled: App.setSetting("orchestrator/workerCwdScope", checked ? "any" : "project")
                    }
                }
            }
        }

        // ---- appearance -------------------------------------------------------------
        AppearanceTab {}

        // ---- models ---------------------------------------------------------------
        Flickable {
            clip: true
            contentHeight: modelsCol.implicitHeight + 8
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            ColumnLayout {
                id: modelsCol
                width: parent.width - 12
                spacing: 10
                SectionHeader { Layout.fillWidth: true; text: "Favourite models" }
                FavouriteModelsEditor { Layout.fillWidth: true }
                SectionHeader { Layout.fillWidth: true; Layout.topMargin: 12; text: "Model tiers" }
                ModelTiersEditor { Layout.fillWidth: true }
            }
        }

        // ---- code index ---------------------------------------------------------------
        Flickable {
            id: codeTab
            clip: true
            contentHeight: codeCol.implicitHeight + 8
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            readonly property string engine: (App.settingsRev, String(App.setting("codeIndex/engine", ""))) || (App.claudeAvailable ? "claude" : "cmd")
            readonly property var totals: App.codeIndex.totals
            onVisibleChanged: if (visible) for (const p of App.codeIndex.projects) if (!p.indexed) App.codeIndex.indexProject(p.path)
            ColumnLayout {
                id: codeCol
                width: parent.width - 12
                spacing: 18
                Text {
                    Layout.fillWidth: true
                    text: "Agents get code tools (code_search, file_outline, find_references, code_map, ask_files) that answer from an index of the project instead of grepping and reading whole files. The structure costs nothing; summaries and ask_files use the small model below. Each answer tells the agent roughly how many tokens it saved."
                    color: Theme.textMuted
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                SettingRow {
                    label: "Code tools for agents"
                    hint: "New conversations in a git project get them (running ones keep the tools they started with)."
                    Toggle {
                        checked: (App.settingsRev, App.setting("codeIndex/enabled", true))
                        onToggled: App.setSetting("codeIndex/enabled", checked)
                    }
                }
                SettingRow {
                    label: "Summary model"
                    hint: "Writes file summaries and answers ask_files. Pick something cheap: it reads whole files."
                    Segmented {
                        stretch: false
                        options: [{ value: "claude", label: "Claude Code", enabled: App.claudeAvailable },
                                  { value: "cmd", label: "Command Code", enabled: App.cmdAvailable }]
                        value: codeTab.engine
                        onActivated: (v) => { App.setSetting("codeIndex/engine", v); App.setSetting("codeIndex/model", "") }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Item { Layout.fillWidth: true }
                    ModelChoice {
                        Layout.preferredWidth: 300
                        engine: codeTab.engine
                        showTier: false
                        model: (App.settingsRev, String(App.setting("codeIndex/model", "")))
                        placeholder: codeTab.engine === "cmd" ? "deepseek/deepseek-v4-flash" : "haiku"
                        defaultHint: codeTab.engine === "cmd" ? "DeepSeek V4 Flash" : "Haiku"
                        onCommitted: (m) => App.setSetting("codeIndex/model", m)
                    }
                }
                SettingRow {
                    label: "Re-summarize after big changes"
                    hint: "Once a project's summaries are on, a file an agent rewrites by at least this share of its lines (or creates) is summarized again after the agent's turn. Smaller edits keep the summary."
                    Segmented {
                        stretch: false
                        options: [25, 40, 50, 65, 80].map(n => ({ value: n, label: n + "%" }))
                        value: (App.settingsRev, Number(App.setting("codeIndex/bigChangePercent", 50)))
                        onActivated: (v) => App.setSetting("codeIndex/bigChangePercent", v)
                    }
                }
                SettingRow {
                    label: "Summary calls at once"
                    hint: "Small files go several to a call."
                    Segmented {
                        stretch: false
                        options: [1, 2, 4, 8].map(n => ({ value: n, label: String(n) }))
                        value: (App.settingsRev, Number(App.setting("codeIndex/parallel", 4)))
                        onActivated: (v) => App.setSetting("codeIndex/parallel", v)
                    }
                }
                Text {
                    Layout.fillWidth: true
                    text: (codeTab.totals.calls || 0) === 0 ? "No code tool calls yet."
                          : "So far: ≈ " + Fmt.tokens(codeTab.totals.tokens) + " tokens saved" + (codeTab.totals.usd > 0 ? " (≈ " + Fmt.cost(codeTab.totals.usd) + ")" : "")
                            + " in " + Fmt.plural(codeTab.totals.calls, "call") + "; the small model used " + Fmt.tokens(codeTab.totals.spentTokens)
                            + " tokens" + (codeTab.totals.spentUsd > 0 ? " (" + Fmt.cost(codeTab.totals.spentUsd) + ")" : "") + "."
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                SectionHeader { Layout.fillWidth: true; text: "Projects" }
                Repeater {
                    model: App.codeIndex.projects
                    delegate: RowLayout {
                        id: projRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 10
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                text: projRow.modelData.name
                                color: Theme.text
                                font.pixelSize: 13
                                font.weight: Font.Medium
                            }
                            Text {
                                Layout.fillWidth: true
                                text: !projRow.modelData.indexed ? (projRow.modelData.building ? "Indexing · " + (projRow.modelData.buildPhase || "starting")
                                                                              + ((projRow.modelData.buildTotal || 0) > 0 ? " " + projRow.modelData.buildDone + " of " + projRow.modelData.buildTotal : "")
                                                                         : projRow.modelData.buildError ? "Indexing failed: " + projRow.modelData.buildError : "Not indexed yet")
                                      : Fmt.plural(projRow.modelData.files, "file") + " · summaries " + projRow.modelData.summarized + "/" + projRow.modelData.summarizable
                                        + (projRow.modelData.stale > 0 ? " · " + projRow.modelData.stale + " outdated" : "")
                                        + (projRow.modelData.state === "running" ? " · summarizing, " + (projRow.modelData.queued || 0) + " to go"
                                           + (projRow.modelData.secondsLeft !== undefined ? ", ~" + Fmt.duration(projRow.modelData.secondsLeft * 1000) + " left" : "")
                                           : projRow.modelData.state === "waiting" ? " · retrying at " + Qt.formatTime(new Date(projRow.modelData.retryAt), "HH:mm:ss")
                                           : projRow.modelData.state === "paused" ? " · paused" : "")
                                        + ((projRow.modelData.failed || 0) > 0 ? " · " + projRow.modelData.failed + " failed" : "")
                                        + (projRow.modelData.auto && projRow.modelData.state !== "running" ? " · auto" : "")
                                        + ((projRow.modelData.calls || 0) > 0 ? " · saved ≈ " + Fmt.tokens(projRow.modelData.savedTokens) : "")
                                        + (projRow.modelData.error ? " · " + projRow.modelData.error : "")
                                color: projRow.modelData.error ? Theme.warning : Theme.textFaint
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                        }
                        Btn {
                            small: true
                            iconName: "code-graph"
                            text: "Map"
                            onClicked: { dlg.close(); Store.openCodeMap(projRow.modelData.path) }
                        }
                        Btn {
                            visible: projRow.modelData.indexed && !projRow.modelData.auto
                            small: true
                            iconName: "sparkles"
                            text: "Summarize"
                            tipText: "Summaries for every source file, then automatic updates after big changes"
                            onClicked: App.codeIndex.summarize(projRow.modelData.path, false)
                        }
                        Btn {
                            visible: projRow.modelData.state === "paused" || projRow.modelData.state === "waiting"
                            small: true
                            iconName: "play"
                            text: "Resume"
                            onClicked: App.codeIndex.resumeSummaries(projRow.modelData.path)
                        }
                        Btn {
                            visible: projRow.modelData.building === true || projRow.modelData.state === "running" || projRow.modelData.state === "waiting"
                                     || projRow.modelData.state === "paused" || (!projRow.modelData.indexed && !!projRow.modelData.buildError)
                            small: true
                            iconName: "refresh"
                            text: "Restart"
                            tipText: "Abandon anything that has hung and start indexing again"
                            onClicked: App.codeIndex.restartIndexing(projRow.modelData.path)
                        }
                        Btn {
                            visible: projRow.modelData.auto === true
                            small: true
                            iconName: "pause"
                            text: "Stop"
                            onClicked: App.codeIndex.stopSummaries(projRow.modelData.path)
                        }
                    }
                }
            }
        }

        // ---- MCP servers and skills -------------------------------------------------
        Flickable {
            clip: true
            contentHeight: accessCol.implicitHeight + 8
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            ColumnLayout {
                id: accessCol
                width: parent.width - 12
                spacing: 12
                Text {
                    Layout.fillWidth: true
                    text: "Which of your installed MCP servers and skills agents are given, unless their expert, project or the new-agent dialog chooses. By default agents get none (the team tools and an expert's own skills always load). Applies to new conversations; one that is running keeps what it started with (changing it would make the model re-read the whole conversation uncached)."
                    color: Theme.textMuted
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                CapabilityPicker {
                    Layout.fillWidth: true
                    cwd: App.defaultCwd
                    allowInherit: false
                    value: dlg.caps
                    onEdited: (v) => { dlg.caps = v; App.setDefaultCapabilities(v) }
                }
            }
        }

        // ---- approvals ----------------------------------------------------------
        ColumnLayout {
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Text {
                    Layout.fillWidth: true
                    text: "What agents may change in Orchestrator itself without asking you. \"Don't ask again\" on an approval card sets that kind to Always allow."
                    color: Theme.textMuted
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                Btn {
                    small: true
                    variant: "ghost"
                    iconName: "rotate-ccw"
                    text: "Reset to defaults"
                    enabled: App.approvals.policies.some(p => p.policy !== p.defaultPolicy)
                    onClicked: {
                        App.approvals.resetPolicies()
                        Store.toast("Approvals reset", "Every kind of change is back to its default", "", "info")
                    }
                }
            }
            Flickable {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentHeight: apprCol.implicitHeight
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                Column {
                    id: apprCol
                    width: parent.width - 12
                    spacing: 0
                    Repeater {
                        model: App.approvals.policies
                        delegate: Item {
                            id: pr
                            required property var modelData
                            required property int index
                            width: apprCol.width
                            height: prRow.implicitHeight + 20
                            Rectangle {
                                visible: pr.index > 0
                                width: parent.width
                                height: 1
                                color: Theme.borderSoft
                            }
                            RowLayout {
                                id: prRow
                                y: 10
                                width: parent.width
                                spacing: 14
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    RowLayout {
                                        spacing: 6
                                        Text {
                                            text: pr.modelData.label
                                            color: Theme.text
                                            font.pixelSize: 13
                                            font.weight: Font.Medium
                                        }
                                        Badge {
                                            visible: pr.modelData.policy !== pr.modelData.defaultPolicy
                                            text: "changed"
                                            tint: Theme.textMuted
                                            implicitHeight: 16
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: (pr.modelData.description || "") !== ""
                                        text: pr.modelData.description || ""
                                        color: Theme.textFaint
                                        font.pixelSize: 12
                                        wrapMode: Text.Wrap
                                    }
                                }
                                Segmented {
                                    stretch: false
                                    segmentHeight: 24
                                    options: [
                                        { value: "ask", label: "Ask" },
                                        { value: "allow", label: "Always allow", tint: Theme.success },
                                        { value: "deny", label: "Never", tint: Theme.danger }
                                    ]
                                    value: pr.modelData.policy
                                    onActivated: (v) => App.approvals.setPolicy(pr.modelData.id, v)
                                }
                            }
                        }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: noteRow.implicitHeight + 18
                radius: Theme.r3
                color: Theme.alpha(Theme.info, 0.06)
                border.color: Theme.alpha(Theme.info, 0.2)
                RowLayout {
                    id: noteRow
                    x: 10
                    y: 9
                    width: parent.width - 20
                    spacing: 8
                    Icon { Layout.alignment: Qt.AlignTop; Layout.topMargin: 1; name: "info"; size: 14; color: Theme.info }
                    Text {
                        Layout.fillWidth: true
                        text: "Worker spawns and smart dispatch always go through the proposal panel, where you pick each job's engine and model."
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        // ---- permissions --------------------------------------------------------
        Flickable {
            clip: true
            contentHeight: permCol.implicitHeight + 8
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            ColumnLayout {
                id: permCol
                width: parent.width - 12
                spacing: 12
                Text {
                    Layout.fillWidth: true
                    text: "Default permission mode for new agents. You can still change it per agent from its header. "
                          + "An orchestrator's workers inherit its mode instead, and follow it when you change it."
                    color: Theme.textMuted
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                Repeater {
                    model: ["claude", "cmd"].concat(App.cursorAvailable ? ["cursor"] : []).concat(App.codexAvailable ? ["codex"] : []).concat(App.opencodeAvailable ? ["opencode"] : []).concat(App.ollamaAvailable ? ["ollama"] : [])
                    delegate: Rectangle {
                        id: eg
                        required property string modelData
                        Layout.fillWidth: true
                        implicitHeight: egCol.implicitHeight + 24
                        radius: Theme.r4
                        color: Theme.surfaceRaised
                        border.color: Theme.border
                        ColumnLayout {
                            id: egCol
                            x: 14
                            y: 12
                            width: parent.width - 28
                            spacing: 10
                            RowLayout {
                                spacing: 8
                                EngineMark { engine: eg.modelData; size: 22 }
                                Text { text: Theme.engineName(eg.modelData); color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                            }
                            Repeater {
                                model: ["standalone", "orchestrator", "worker"]
                                delegate: RowLayout {
                                    id: rr
                                    required property string modelData
                                    readonly property var modes: App.permissionModesFor(eg.modelData)
                                    Layout.fillWidth: true
                                    spacing: 12
                                    Text {
                                        Layout.preferredWidth: 110
                                        text: Theme.roleLabel(rr.modelData)
                                        color: Theme.textSecondary
                                        font.pixelSize: 13
                                    }
                                    Combo {
                                        Layout.fillWidth: true
                                        model: rr.modes
                                        labelFn: (v) => Theme.permissionModeLabel(v) + "  ·  " + v
                                        hintFn: (v) => Theme.permissionModeHint(v)
                                        tintFn: (v) => Theme.permissionModeColor(v)
                                        currentIndex: (dlg.rev, Math.max(0, rr.modes.indexOf(App.defaultPermissionMode(eg.modelData, rr.modelData))))
                                        onActivated: (i) => App.setSetting("permissionMode/" + eg.modelData + "/" + rr.modelData, rr.modes[i])
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // ---- logins ---------------------------------------------------------------
        LoginsTab {}

        // ---- boxes (basebox) ------------------------------------------------------
        BoxesTab {}

        // ---- engines ------------------------------------------------------------
        ColumnLayout {
            spacing: 10
            Repeater {
                model: [
                    { engine: "claude", ok: App.claudeAvailable, version: App.claudeVersion, bin: "claude" },
                    { engine: "cmd", ok: App.cmdAvailable, version: App.cmdVersion, bin: "cmd" },
                    { engine: "cursor", ok: App.cursorAvailable, version: App.cursorVersion, bin: "agent" },
                    { engine: "codex", ok: App.codexAvailable, version: App.codexVersion, bin: "codex" },
                    { engine: "opencode", ok: App.opencodeAvailable, version: App.opencodeVersion, bin: "opencode" }
                ].concat(App.ollamaAvailable ? [{ engine: "ollama", ok: true, version: "", bin: "ollama" }] : [])
                delegate: Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: 64
                    radius: Theme.r4
                    color: Theme.surfaceRaised
                    border.color: Theme.border
                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 12
                        EngineMark { engine: modelData.engine; size: 32 }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text { text: Theme.engineName(modelData.engine); color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold }
                            Text {
                                text: modelData.ok ? "`" + modelData.bin + "` on PATH" : "`" + modelData.bin + "` was not found on PATH"
                                color: Theme.textMuted
                                font.pixelSize: 12
                            }
                        }
                        Badge {
                            text: modelData.ok ? (modelData.version ? "v" + modelData.version : "Available") : "Missing"
                            tint: modelData.ok ? Theme.success : Theme.danger
                            mono: modelData.ok && modelData.version !== ""
                        }
                    }
                }
            }
            FormRow {
                Layout.topMargin: 6
                label: "Orchestration hub"
                hint: "Workers and orchestrators exchange side-channel messages through this socket"
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 32
                    radius: Theme.r2
                    color: Theme.bgInset
                    border.color: Theme.border
                    Text {
                        x: 10
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 20
                        text: App.hubSocket || "—"
                        color: Theme.textSecondary
                        font.family: Theme.fontMono
                        font.pixelSize: 12
                        elide: Text.ElideMiddle
                    }
                }
            }
            Item { Layout.fillHeight: true }
        }

        // ---- phone (remote access for the Android app) -----------------------------
        Flickable {
            id: phoneTab
            readonly property var ra: App.remoteAccess
            clip: true
            contentWidth: width
            contentHeight: phoneCol.implicitHeight + 8
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            ColumnLayout {
                id: phoneCol
                width: phoneTab.width - 12
                spacing: 18
                SettingRow {
                    label: "Remote access"
                    hint: phoneTab.ra && !phoneTab.ra.available
                          ? "Not available in this window (demo or private server)."
                          : "Lets the Orchestrator app on your phone or tablet show your agents and answer them, "
                            + "over the local network. Phones need the 6-digit pairing PIN below."
                    Toggle {
                        enabled: phoneTab.ra !== null && phoneTab.ra.available
                        checked: phoneTab.ra !== null && phoneTab.ra.enabled
                        onToggled: phoneTab.ra.enabled = checked
                    }
                }
                // status
                RowLayout {
                    Layout.fillWidth: true
                    visible: phoneTab.ra !== null && phoneTab.ra.enabled
                    spacing: 8
                    StatusDot { status: phoneTab.ra && phoneTab.ra.listening ? "idle" : "error" }
                    Text {
                        Layout.fillWidth: true
                        text: !phoneTab.ra ? ""
                              : phoneTab.ra.listening
                                ? "Listening on port " + phoneTab.ra.port + " · "
                                  + (phoneTab.ra.devices.length === 0 ? "no phone connected"
                                     : phoneTab.ra.devices.length + " connected: " + phoneTab.ra.devices.join(", "))
                                : "Not listening" + (phoneTab.ra.error ? ": " + phoneTab.ra.error : "")
                        color: phoneTab.ra && phoneTab.ra.listening ? Theme.textSecondary : Theme.danger
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }
                FormRow {
                    visible: phoneTab.ra !== null && phoneTab.ra.enabled
                    label: "Pair a phone"
                    hint: "In the app: pick this computer under \"On this network\", enter the PIN once"
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Repeater {
                            model: [
                                { label: "Computer", value: phoneTab.ra ? (phoneTab.ra.addresses.join("  ·  ") || "this computer's address") : "" },
                                { label: "Port", value: phoneTab.ra ? String(phoneTab.ra.port) : "" },
                                { label: "Pairing PIN", value: phoneTab.ra ? phoneTab.ra.pairingCode : "", copy: true }
                            ]
                            delegate: RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: 10
                                Text { Layout.preferredWidth: 100; text: modelData.label; color: Theme.textMuted; font.pixelSize: 12 }
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: 32
                                    radius: Theme.r2
                                    color: Theme.bgInset
                                    border.color: Theme.border
                                    Text {
                                        x: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: parent.width - 20
                                        text: modelData.value
                                        color: Theme.text
                                        font.family: Theme.fontMono
                                        font.pixelSize: modelData.copy ? 18 : 12
                                        font.letterSpacing: modelData.copy ? 4 : 0
                                        elide: Text.ElideRight
                                    }
                                }
                                Btn {
                                    visible: modelData.copy === true
                                    small: true
                                    iconName: "copy"
                                    text: "Copy"
                                    onClicked: { App.copyToClipboard(modelData.value); Store.toast("Pairing PIN copied", "", "", "success") }
                                }
                            }
                        }
                        RowLayout {
                            spacing: 8
                            Btn {
                                small: true
                                iconName: "refresh"
                                text: "New pairing PIN"
                                tipText: "Phones paired with the current PIN are disconnected and have to pair again"
                                onClicked: phoneTab.ra.newPairingCode()
                            }
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: phoneTab.ra !== null && phoneTab.ra.enabled
                    text: "The connection isn't encrypted: use it on a network you trust, or over a VPN such as Tailscale. "
                          + "Phones can do what this window can, except quit Orchestrator. "
                          + "Firewall: allow TCP and UDP port " + (phoneTab.ra ? phoneTab.ra.port : 7420) + "."
                    color: Theme.textFaint
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }
        }

        // ---- shortcuts ----------------------------------------------------------
        Flickable {
            clip: true
            contentHeight: keysCol.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            ColumnLayout {
                id: keysCol
                width: parent.width - 12
                spacing: 0
                Repeater {
                    model: [
                        ["Command palette", "Ctrl+K"], ["Switch project", "Ctrl+P"], ["New agent", "Ctrl+N"],
                        ["Grab session", "Ctrl+G"], ["Mission Control", "Ctrl+M"], ["Workflows", "Ctrl+Shift+W"],
                        ["Ask a side question (btw)", "Ctrl+Shift+B"],
                        ["Switch to agent 1…9", "Ctrl+1"], ["Toggle inspector", "Ctrl+I"],
                        ["New shell terminal", "Ctrl+T"], ["Settings", "Ctrl+,"], ["Rename agent", "F2"],
                        ["Remove agent (sidebar)", "Alt+click"],
                        ["Zoom in", "Ctrl+="], ["Zoom out", "Ctrl+-"], ["Reset zoom", "Ctrl+0"],
                        ["Send message", "Enter"], ["New line", "Shift+Enter"], ["Interrupt (empty composer)", "Esc"],
                        ["Create agent (in dialog)", "Ctrl+Enter"], ["Close dialog", "Esc"],
                        ["Save project context / workflow", "Ctrl+S"], ["Start drafting (Workflows goal)", "Ctrl+Enter"],
                        ["Start feature team (project overview)", "Ctrl+Enter"], ["Ask btw question", "Enter"]
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        Text { Layout.fillWidth: true; text: modelData[0]; color: Theme.textSecondary; font.pixelSize: 13 }
                        Kbd { keys: modelData[1] }
                    }
                }
            }
        }
    }

    footerLeft: [
        Text {
            text: "Settings are saved automatically."
            color: Theme.textFaint
            font.pixelSize: 12
        }
    ]
    footerItems: [
        Btn { variant: "primary"; text: "Done"; onClicked: dlg.close() }
    ]
}
