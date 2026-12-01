import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Orchestrator

ApplicationWindow {
    id: win
    property string startView: "agent"
    property string startAgent: ""
    property bool demoMode: false
    property real startZoom: 0
    property string startTheme: ""
    property bool startSquare: false
    property bool startCompact: false
    property string startTermCmd: ""
    // The markdown a pending export writes (set when the user picks a file).
    property string exportMarkdown: ""

    // ---- window geometry ---------------------------------------------------------
    // --size (startSizeGiven) gives the default; otherwise the window opens where it was last
    // time (ui/window/*), falling back to the default centred. Writes are debounced, so a live
    // resize (or a drag) doesn't write settings on every frame.
    property bool startSizeGiven: false
    property bool geometryReady: false
    function restoreGeometry() {
        if (!startSizeGiven && !demoMode) {
            const w = Number(App.setting("ui/window/width", 0))
            const h = Number(App.setting("ui/window/height", 0))
            const saved = !isNaN(w) && w > 0 && !isNaN(h) && h > 0
            if (saved) {
                win.width = w
                win.height = h
                win.x = Number(App.setting("ui/window/x", win.x))
                win.y = Number(App.setting("ui/window/y", win.y))
            } else {
                win.centerOnScreen()
            }
            // A monitor that is gone (undocked, unplugged) shouldn't strand the window off-screen.
            if (!onScreen()) win.centerOnScreen()
            if (boolSetting("ui/window/maximized", false)) win.showMaximized()
        }
        geometryReady = true
    }
    function centerOnScreen() {
        const s = win.screen
        if (!s) return
        win.x = s.virtualX + Math.round((s.width - win.width) / 2)
        win.y = s.virtualY + Math.round((s.height - win.height) / 2)
    }
    function onScreen() {
        const screens = Qt.application.screens
        if (!screens || screens.length === 0) return true   // no screen info: keep the saved position
        const r = Qt.rect(x, y, width, height)
        for (const s of screens) {
            if (s.virtualX === undefined || !s.width) continue
            const sr = Qt.rect(s.virtualX, s.virtualY, s.width, s.height)
            if (sr.x + sr.width > r.x && r.x + r.width > sr.x
                    && sr.y + sr.height > r.y && r.y + r.height > sr.y) return true
        }
        return false
    }
    function saveGeometry() {
        if (demoMode || !geometryReady) return
        if (visibility === Window.Maximized) { App.setSetting("ui/window/maximized", true); return }
        App.setSetting("ui/window/maximized", false)
        App.setSetting("ui/window/x", x)
        App.setSetting("ui/window/y", y)
        App.setSetting("ui/window/width", width)
        App.setSetting("ui/window/height", height)
    }
    Timer {
        id: geomSave
        interval: 500
        onTriggered: win.saveGeometry()
    }
    onXChanged: geomSave.restart()
    onYChanged: geomSave.restart()
    onWidthChanged: geomSave.restart()
    onHeightChanged: geomSave.restart()
    onVisibilityChanged: geomSave.restart()

    width: 1440
    height: 900
    minimumWidth: 960
    minimumHeight: 600
    visible: true
    color: "transparent"   // the themes paint their own backdrop; a framed one is translucent
    title: App.currentAgent && Store.view === "agent" ? App.currentAgent.name + " — Orchestrator" : "Orchestrator"
    font.family: Theme.fontSans
    font.pixelSize: 13

    // The window body: opaque, or (framed theme) translucent (the compositor may blur behind it).
    Rectangle {
        anchors.fill: parent
        z: -1
        color: Theme.framed ? Theme.alpha(Theme.win, Theme.winAlpha) : Theme.bg
    }

    // logical (zoomed) size of the content
    readonly property real logicalWidth: width / Store.uiScale
    readonly property bool inspectorShown: Store.inspectorVisible && Store.view === "agent"
                                           && App.currentAgent !== null && logicalWidth >= 1080

    // Closing the window: ask whether the server (and the agents) keep running, unless the answer was
    // remembered (ui/closeAction: ask | keep | quit). Nothing to ask for a private (demo) server or none.
    property bool closeConfirmed: false
    onClosing: (close) => {
        if (closeConfirmed || demoMode || Backend.privateServer || !Backend.connected) return
        const action = String(App.setting("ui/closeAction", "ask"))
        if (action === "keep") return
        close.accepted = false
        if (action === "quit") { Backend.quitServer(); return } // the window closes when the server is gone
        if (win.visibility === Window.Minimized) win.showNormal()
        win.raise()
        win.requestActivate()
        closeDialog.open()
    }

    function boolSetting(key, def) {
        const v = App.setting(key, def)
        return v === true || v === "true"
    }

    Component.onCompleted: {
        Store.demo = demoMode
        restoreGeometry()
        if (startZoom > 0) Store.uiScale = startZoom
        else Store.restoreZoom()
        Store.restoreWidths()
        // appearance: the saved choices, over the theme's own defaults
        const savedTheme = startTheme !== "" ? startTheme : String(App.setting("ui/theme", "dark"))
        Theme.corners = startSquare ? "square" : String(App.setting("ui/corners", boolSetting("ui/square", false) || savedTheme === "mocha" ? "square" : "soft"))
        Theme.accentOverride = String(App.setting("ui/accent", ""))
        Theme.panelOpacity = Number(App.setting("ui/opacity", 70)) / 100
        Theme.glass = boolSetting("ui/glass", true)
        Theme.compact = startCompact || boolSetting("ui/compact", false)
        Theme.bootFont = Qt.application.font.family
        console.log("[theme] startTheme='" + startTheme + "' saved='" + String(App.setting("ui/theme", "<unset>")) + "' applying='" + savedTheme + "'")
        Theme.apply(savedTheme)
        Store.inspectorVisible = boolSetting("ui/inspector", true)
        Store.toastsEnabled = boolSetting("ui/toasts", true)
        if (startAgent !== "") {
            for (let i = 0; i < App.agents.count; ++i) {
                const a = App.agents.at(i)
                if (a.id === startAgent || a.name === startAgent) { App.currentAgent = a; break }
            }
        } else if (!Store.restoreView()) {
            Store.view = App.currentAgent ? "agent" : "mission"   // nothing saved to resume
        }
        Store.initProjects()
        Qt.callLater(applyStartView)
        if (startTermCmd !== "")
            Qt.callLater(() => Store.openTerminal({ title: "test", program: "bash", args: ["-c", startTermCmd], cwd: App.homePath() }))
    }
    // Where the window was left, for the next start. Not while --view/--agent picked a screen
    // for this run: that run's screen isn't the one to come back to.
    readonly property bool startViewGiven: startView !== "agent" || startAgent !== ""
    Connections {
        target: Store
        function onViewChanged() { Store.navRecord(); Qt.callLater(win.saveViewState) }
    }
    Connections {
        target: App
        function onCurrentAgentChanged() { Store.navRecord(); Qt.callLater(win.saveViewState) }
    }
    function saveViewState() {
        if (!win.startViewGiven) Store.saveView()
    }

    // --view handling (screenshots / testing)
    function applyStartView() {
        switch (startView) {
        case "mission": Store.view = "mission"; break
        case "grab": grabDialog.open(); break
        case "new": Store.requestNewAgent(); break
        case "new-expert": Store.pendingExpertId = (App.workspace.experts[0] || {}).id || ""; Store.requestNewAgent(); break
        case "settings": settingsDialog.open(); break
        case "settings-phone": Store.settingsTab = "phone"; settingsDialog.open(); break
        case "palette": palette.open(); break
        case "terminal": Store.openShell(); break
        case "inspector-off": Store.inspectorVisible = false; break
        case "inspector-files": Store.showInspectorTab("files"); break
        case "remove": if (App.currentAgent) removeDialog.openFor(App.currentAgent); break
        case "close": closeDialog.open(); break
        case "close-window": win.close(); break  // as the title bar's close button
        case "open-terminal": if (App.currentAgent) openTermDialog.openFor(App.currentAgent); break
        case "rename": if (App.currentAgent) Store.startRename(App.currentAgent.id, "header"); break
        case "toasts":
            toasts.push("backend finished", "Callback route done; rotating refresh tokens on every use.", App.currentAgent ? App.currentAgent.id : "", "success")
            toasts.push("Permission needed", "backend wants to run Bash: npm run test -- server/auth", "", "attention")
            break
        case "stopped": if (App.currentAgent) App.currentAgent.stop(); break   // demo agents only
        case "zoom": Store.uiScale = 1.25; break
        case "settings-appearance": Store.openSettings("appearance"); break
        case "settings-models": Store.openSettings("models"); break
        case "settings-access": Store.openSettings("access"); break
        case "settings-codeindex": Store.openSettings("codeindex"); break
        case "codemap": Store.openCodeMap(App.defaultCwd); break   // the default directory's project
        case "codemap-file": Store.openCodeMap(App.defaultCwd, "src/core/Agent.h"); break
        case "new-caps": Store.requestNewAgent(); newAgentDialog.capsOpen = true; break
        case "experts-access": {
            Store.openExperts()
            const ep = page(expertsPage)
            if (ep) {
                if (App.workspace.experts.length > 0) ep.select(App.workspace.experts[0].id)
                else ep.newExpert()
                ep.aiOpen = false
                ep.tab = "access"
            }
            break
        }
        case "settings-approvals": Store.openSettings("approvals"); break
        case "goals": Store.openGoals(); break
        case "new-goal": Store.openGoals(); page(goalsPage).newGoal(Store.currentProject, ""); break
        case "backlogs": Store.openBacklogs(); break
        case "experts": Store.openExperts(); break
        case "screenshots": Store.openScreenshots(); break
        case "codemap": Store.openCodeMap(Store.currentProject); break
        case "searchchats": Store.openSearchChats(); break
        case "cost": Store.openCost(); break
        case "products": Store.openProducts(); break
        case "dispatch": if (App.currentAgent) dispatchDialog.openFor(App.currentAgent); break
        case "usage": Store.usagePopoverRequested(); break
        case "usage-use":
            // dev preview of the "use it" state (fake forecast)
            Store.forecastOverride = {
                status: "use", message: "~45% of your weekly quota will be unused at the reset in 20 h.", sampleCount: 12, updatedAt: new Date(),
                fiveHour: { used: 0.18, projected: 0.4, hoursLeft: 3.5, resetsAt: new Date(Date.now() + 3.5 * 3600000), status: "ok",
                            advice: "Plenty of room in this window." },
                sevenDay: { used: 0.41, projected: 0.55, unusedAtReset: 0.45, hoursLeft: 20, resetsAt: new Date(Date.now() + 20 * 3600000),
                            status: "use", advice: "Use it or lose it: about 45% of the weekly limit expires unused." }
            }
            Store.openMission()
            Store.usagePopoverRequested()
            break
        case "goal-agent": {
            const gs = App.goals.goals
            if (gs.length > 0 && gs[0].agentId) Store.openAgentId(gs[0].agentId)
            break
        }
        case "rewind": {
            const a = App.currentAgent
            if (a) {
                const n = a.transcript.count
                for (let i = 0; i < n; ++i) {
                    const it = a.transcript.get(i)
                    if (it.kind === "user") { rewindDialog.openFor(a, it.itemId, it.text); break }
                }
            }
            break
        }
        case "project-defaults": projectContextDialog.openFor(Store.currentProject); projectContextDialog.showDefaults = true; break
        case "power": Store.powerPopoverRequested(); break
        case "power-armed": App.power.arm({ action: "poweroff" }); Store.powerPopoverRequested(); break
        case "power-countdown": powerCountdown.open(); break
        case "workflows": Store.openWorkflows(); break
        case "workflow-draft": Store.draftWorkflow(Store.currentProject); break
        case "project": Store.openProject(Store.currentProject); break
        case "project-context": Store.projectContextRequested(Store.currentProject); break
        case "switcher": Store.projectSwitcherRequested(); break
        case "all-projects": Store.showAllProjects(); break
        case "btw": agentView.openBtw(); break
        case "new-orch": Store.pendingRole = "orchestrator"; Store.requestNewAgent(); break
        case "spawn": if (App.currentAgent) App.currentAgent.confirmSpawns = true; break
        case "zoom-out": Store.uiScale = 0.8; break
        default: break
        }
    }

    // Pages are created the first time they're shown (or called into), then kept for their state.
    component Page: Loader {
        property string view
        property bool current: Store.view === view
        property bool used: false
        anchors.fill: parent
        visible: current
        active: current || used
        onLoaded: used = true
    }
    function page(p) {
        p.used = true
        return p.item
    }

    function runAction(action) {
        const a = App.currentAgent
        switch (action) {
        case "new": Store.requestNewAgent(); break
        case "grab": grabDialog.open(); break
        case "mission": Store.openMission(); break
        case "workflows": Store.openWorkflows(); break
        case "switcher": Store.projectSwitcherRequested(); break
        case "allProjects": Store.showAllProjects(); break
        case "projectOverview": Store.openProject(Store.currentProject); break
        case "projectContext": Store.projectContextRequested(Store.currentProject); break
        case "btw": agentView.openBtw(); break
        case "helper": Store.openHelper(); break
        case "goals": Store.openGoals(); break
        case "newGoal": Store.openGoals(); page(goalsPage).newGoal(a ? a.projectPath : Store.currentProject, ""); break
        case "backlogs": Store.openBacklogs(); break
        case "newBacklog": Store.openBacklogs(); page(backlogsPage).newBacklog(a ? a.projectPath : Store.currentProject); break
        case "experts": Store.openExperts(); break
        case "buildExpert": Store.openExperts(); page(expertsPage).openBuilder(""); break
        case "screenshots": Store.openScreenshots(); break
        case "codeMap": Store.openCodeMap(Store.currentProject); break
        case "searchChats": Store.openSearchChats(); break
        case "cost": Store.openCost(); break
        case "askScreenshots": Store.openScreenshots(); page(screenshotsPage).askForScreenshots(a ? a.id : ""); break
        case "products": Store.openProducts(); break
        case "dispatch": if (a) dispatchDialog.openFor(a); break
        case "usage": Store.usagePopoverRequested(); break
        case "resumeAll": App.resumeAll(); break
        case "power": Store.powerPopoverRequested(); break
        case "powerCancel": App.power.disarm(); toasts.push("Power off cancelled", "", "", "info"); break
        case "powerAgent":
            if (a) {
                const o = App.power.lastOptions()
                App.power.arm({ action: o.action, ignoreWaiting: o.ignoreWaiting, scopeAgentId: a.id })
                toasts.push("Will " + (o.action === "poweroff" ? "power off" : o.action) + " when " + a.name + " finishes", "You'll get a countdown first.", a.id, "info")
            }
            break
        case "cmdUsage": App.cmdUsage.refresh(); toasts.push("Checking Command Code usage", "Reading /usage in a hidden session…", "", "info"); break
        case "cursorUsage": App.cursorUsage.refresh(); toasts.push("Checking Cursor Agent usage", "Reading your Cursor plan…", "", "info"); break
        case "approvals": Store.openSettings("approvals"); break
        case "projectDefaults": projectContextDialog.openFor(Store.currentProject); projectContextDialog.showDefaults = true; break
        case "cleanupMerged":
            App.workspace.cleanupMerged(Store.currentProject, r => {
                const n = (r.removed || []).length
                toasts.push(n > 0 ? "Removed " + Fmt.plural(n, "merged branch", "merged branches") : "No merged branches to remove",
                            n > 0 ? r.removed.join(", ") : ((r.skipped || []).map(x => x.branch + ": " + x.reason).join("\n")), "", n > 0 ? "success" : "info")
            })
            break
        case "rewind":
            if (a) {
                // the latest of your messages that can be rewound to
                for (let i = a.transcript.count - 1; i >= 0; --i) {
                    const it = a.transcript.get(i)
                    if (it.kind === "user" && it.meta && it.meta.entryId) { rewindDialog.openFor(a, it.itemId, it.text); break }
                    if (i === 0) toasts.push("Nothing to rewind", a.name + " has no saved messages of yours yet", a.id, "info")
                }
            }
            break
        case "shell": Store.openShell(); break
        case "settings": settingsDialog.open(); break
        case "closeWindow": Qt.quit(); break             // the server and its agents carry on
        case "quitServer": Backend.quitServer(); break  // everything stops; the window closes with it
        case "inspector": Store.inspectorVisible = !Store.inspectorVisible; break
        case "zoomIn": Store.zoomIn(); break
        case "zoomOut": Store.zoomOut(); break
        case "zoomReset": Store.zoomReset(); break
        case "interrupt": if (a) a.interrupt(); break
        case "stop": if (a) a.stop(); break
        case "resume": if (a) a.resume(); break
        case "terminal": if (a) openTermDialog.openFor(a); break
        case "rename": if (a) { Store.openAgent(a); Store.startRename(a.id, "header") } break
        case "copySession":
            if (a) { App.copyToClipboard(a.sessionId); toasts.push("Session ID copied", a.sessionId, "", "success") }
            break
        case "copyConversation":
            Store.copyConversation(a)
            break
        case "exportConversation":
            Store.exportConversation(a)
            break
        case "exportAllChats":
            exportAllDialog.open()
            break
        }
    }

    // ---- content (scaled by the UI zoom) ------------------------------------------
    Item {
        id: scaler
        width: win.width / Store.uiScale
        height: win.height / Store.uiScale
        scale: Store.uiScale
        transformOrigin: Item.TopLeft

        WindowFrame {
            anchors.fill: parent

            RowLayout {
                anchors.fill: parent
                spacing: 0

                Sidebar {
                    Layout.fillHeight: true
                    Layout.preferredWidth: Store.sidebarWidth
                    Layout.minimumWidth: Store.sidebarMinWidth
                    Layout.maximumWidth: Store.sidebarMaxWidth
                }
                ResizeHandle {
                    targetWidth: Store.sidebarWidth
                    direction: 1
                    onResizeRequested: (w) => Store.setSidebarWidth(w)
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    Page {
                        current: Store.view === "mission" || (Store.view === "agent" && App.currentAgent === null)
                        sourceComponent: MissionControl {}
                    }
                    AgentView {
                        id: agentView
                        anchors.fill: parent
                        visible: Store.view === "agent" && App.currentAgent !== null
                        agent: App.currentAgent
                    }
                    Page {
                        view: "terminal"
                        sourceComponent: TerminalArea {}
                    }
                    Page {
                        id: workflowsPage
                        view: "workflows"
                        sourceComponent: WorkflowsPage {
                            onAgentStarted: (a) => Store.openAgent(a)
                            onUseWorkflowRequested: (id) => {
                                Store.pendingWorkflowId = id
                                Store.pendingRole = "orchestrator"
                                Store.requestNewAgent()
                            }
                        }
                    }
                    Page {
                        id: expertsPage
                        view: "experts"
                        sourceComponent: ExpertsPage {
                            onAgentStarted: (a) => Store.openAgent(a)
                        }
                    }
                    Page {
                        id: backlogsPage
                        view: "backlogs"
                        sourceComponent: BacklogsPage {
                            onAgentStarted: (a) => Store.openAgent(a)
                            onOpenAgentRequested: (id) => Store.openAgentId(id)
                            onOpenExpertRequested: (id) => { Store.openExperts(); if (id !== "") win.page(expertsPage).select(id) }
                            onCreateExpertRequested: { Store.openExperts(); win.page(expertsPage).openBuilder("") }
                        }
                    }
                    Page {
                        id: screenshotsPage
                        view: "screenshots"
                        sourceComponent: ScreenshotsPage {
                            onOpenAgentRequested: (id) => Store.openAgentId(id)
                        }
                    }
                    Page {
                        view: "products"
                        sourceComponent: ProductsPage {}
                    }
                    Page {
                        id: goalsPage
                        view: "goals"
                        sourceComponent: GoalsPage {
                            onOpenAgentRequested: (id) => Store.openAgentId(id)
                            onGoalStarted: (goalId, agent) => { if (agent) Store.openAgent(agent) }
                        }
                    }
                    Page {
                        id: searchChatsPage
                        view: "searchchats"
                        sourceComponent: SearchChatsPage {}
                    }
                    Page {
                        view: "cost"
                        sourceComponent: CostPage {
                            onOpenAgentRequested: (id) => Store.openAgentId(id)
                        }
                    }
                    Page {
                        id: codeMapPage
                        view: "codemap"
                        sourceComponent: CodeMapPage {}
                    }
                    Page {
                        view: "project"
                        sourceComponent: ProjectOverview {
                            projectPath: Store.currentProject
                            onEditContextRequested: (p) => projectContextDialog.openFor(p)
                            onNewAgentRequested: (p) => Store.requestNewAgent(p)
                            onWorkflowBuilderRequested: (p) => Store.draftWorkflow(p)
                            onManageWorkflowsRequested: Store.openWorkflows()
                            onAgentStarted: (a) => Store.openAgent(a)
                        }
                    }
                }

                ResizeHandle {
                    visible: win.inspectorShown
                    targetWidth: Store.inspectorWidth
                    direction: -1
                    onResizeRequested: (w) => Store.setInspectorWidth(w)
                }
                Inspector {
                    visible: win.inspectorShown
                    Layout.fillHeight: true
                    Layout.preferredWidth: Store.inspectorWidth
                    Layout.minimumWidth: Store.inspectorMinWidth
                    Layout.maximumWidth: Store.inspectorMaxWidth
                    agent: App.currentAgent
                }
            }
        }

        Loader {
            anchors.fill: parent
            z: 50
            active: win.startView === "cards"
            source: "transcript/CardsPreview.qml"
        }

        ToastHost {
            id: toasts
            z: 100
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 16
            anchors.bottomMargin: 20
        }

        ServerBanner {
            z: 200
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: 80 // below the agent header
        }
    }

    // ---- zoom HUD ------------------------------------------------------------
    Rectangle {
        id: zoomHud
        anchors.horizontalCenter: parent.horizontalCenter
        y: 18
        z: 1000
        width: hudRow.implicitWidth + 28
        height: 34
        radius: Theme.rad(17)
        color: Theme.surfaceRaised
        border.color: Theme.borderStrong
        opacity: 0
        visible: opacity > 0
        Row {
            id: hudRow
            anchors.centerIn: parent
            spacing: 8
            Icon { name: "search"; size: 14; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
            Text {
                text: Math.round(Store.uiScale * 100) + "%"
                color: Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
                font.family: Theme.fontMono
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: "Ctrl+0 to reset"
                visible: Math.abs(Store.uiScale - 1) > 0.001
                color: Theme.textFaint
                font.pixelSize: 12
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        SequentialAnimation {
            id: hudAnim
            NumberAnimation { target: zoomHud; property: "opacity"; to: 1; duration: 90 }
            PauseAnimation { duration: 1100 }
            NumberAnimation { target: zoomHud; property: "opacity"; to: 0; duration: 300 }
        }
    }

    // ---- dialogs ------------------------------------------------------------------
    NewAgentDialog { id: newAgentDialog }
    GrabDialog { id: grabDialog }
    SettingsDialog { id: settingsDialog }
    RemoveAgentDialog { id: removeDialog }
    CloseDialog {
        id: closeDialog
        onKeepRunning: { win.closeConfirmed = true; win.close() }
        onQuitAll: Backend.quitServer()
    }
    OpenInTerminalDialog { id: openTermDialog }
    ProjectContextDialog { id: projectContextDialog }
    NewBoxDialog { id: newBoxDialog }
    AddProjectDialog { id: addProjectDialog }
    DispatchDialog { id: dispatchDialog }
    RewindDialog { id: rewindDialog }
    FileDialog {
        id: exportDialog
        title: "Export conversation as Markdown"
        fileMode: FileDialog.SaveFile
        nameFilters: ["Markdown (*.md)", "Text (*.txt)"]
        defaultSuffix: "md"
        onAccepted: {
            const path = App.saveTextFile(String(selectedFile), win.exportMarkdown)
            toasts.push(path !== "" ? "Conversation saved" : "Could not save the conversation",
                        path !== "" ? App.shortenPath(path) : String(selectedFile), "", path !== "" ? "success" : "error")
        }
    }
    FolderDialog {
        id: exportAllDialog
        title: "Export all chats to a folder"
        currentFolder: Ui.fileUrl(App.homePath() + "/Downloads")
        onAccepted: {
            const n = App.exportAllChats(String(selectedFolder))
            if (n >= 0)
                toasts.push(n === 1 ? "1 chat exported" : n + " chats exported", App.shortenPath(decodeURIComponent(String(selectedFolder).replace(/^file:\/\//, ""))), "", "success")
        }
    }
    ConfirmActionDialog {
        id: linkDialog
        property string url: ""
        title: "Open this link?"
        message: "This link in an agent's message isn't a web page. It may open a local file or another app — only continue if you expected it."
        detail: url
        confirmText: "Open"
        confirmIcon: "external-link"
        onConfirmed: { Qt.openUrlExternally(url); close() }
    }
    PowerCountdownDialog { id: powerCountdown }
    ScreenshotLightbox {
        id: imageViewer
        gallery: false
        onOpenAgentRequested: (id) => Store.openAgentId(id)
    }
    Connections {
        target: App.power
        function onPostponed(reason) { toasts.push("Power off postponed", reason, "", "info") }
    }
    CommandPalette {
        id: palette
        onActionRequested: (action) => win.runAction(action)
    }

    Connections {
        target: Store
        function onNewAgentRequested() { newAgentDialog.open() }
        function onGrabRequested() { grabDialog.open() }
        function onSettingsRequested() { settingsDialog.open() }
        function onPaletteRequested() { palette.opened ? palette.close() : palette.open() }
        function onRemoveRequested(agent) { removeDialog.openFor(agent) }
        function onRemoveManyRequested(agents) { removeDialog.openForMany(agents) }
        function onOpenInTerminalRequested(agent) { openTermDialog.openFor(agent) }
        function onToast(title, body, agentId, level) { toasts.push(title, body, agentId, level) }
        function onZoomChanged() { hudAnim.restart() }
        function onProjectContextRequested(path) { projectContextDialog.openFor(path) }
        function onBoxRequested(path) { newBoxDialog.openFor(path) }
        function onAddProjectRequested() { addProjectDialog.open() }
        function onWorkflowDraftRequested(path) { page(workflowsPage).draftForProject(path) }
        function onDispatchRequested(agent) { dispatchDialog.openFor(agent) }
        function onRewindRequested(agent, itemId, text) { rewindDialog.openFor(agent, itemId, text) }
        function onExternalLinkRequested(url) { linkDialog.url = url; linkDialog.open() }
        function onNewBacklogRequested(path) { Store.openBacklogs(); page(backlogsPage).newBacklog(path) }
        function onImageViewRequested(agent, path, when, inBox) { imageViewer.showImage(path, agent, when, inBox) }
        function onScreenshotsRequested(agent) { Store.openScreenshots(); page(screenshotsPage).askForScreenshots(agent ? agent.id : "") }
        function onExportRequested(agent, markdown) {
            win.exportMarkdown = markdown
            exportDialog.currentFile = Ui.fileUrl(App.homePath() + "/Downloads/" + Store.exportFileName(agent))
            exportDialog.open()
        }
    }
    Connections {
        target: App
        function onNotify(title, body, agentId, level) { toasts.push(title, body, agentId, level) }
    }
    Connections {
        target: App.scanner
        function onGrabbed(agent) {
            Store.openAgent(agent)
            toasts.push("Session grabbed", agent ? agent.name + " is now running here" : "", agent ? agent.id : "", "success")
        }
    }

    // ---- shortcuts --------------------------------------------------------------
    Shortcut { sequences: ["Ctrl+N"]; onActivated: Store.requestNewAgent() }
    Shortcut { sequences: ["Ctrl+G"]; onActivated: grabDialog.open() }
    // Ctrl+K belongs to the shell inside embedded terminals; Ctrl+Shift+P always works.
    Shortcut { sequences: ["Ctrl+K", "Ctrl+Shift+P"]; onActivated: palette.opened ? palette.close() : palette.open() }
    Shortcut { sequences: ["Ctrl+M"]; onActivated: Store.openMission() }
    Shortcut { sequences: ["Ctrl+,"]; onActivated: settingsDialog.open() }
    Shortcut { sequences: ["Ctrl+I"]; onActivated: Store.inspectorVisible = !Store.inspectorVisible }
    Shortcut { sequences: ["Ctrl+T"]; onActivated: Store.openShell() }
    Shortcut { sequences: ["Ctrl+P"]; onActivated: Store.projectSwitcherRequested() }
    Shortcut { sequences: ["F1"]; onActivated: Store.openHelper() }
    Shortcut { sequences: ["Ctrl+Shift+W"]; onActivated: Store.openWorkflows() }
    Shortcut { sequences: ["Ctrl+Shift+F"]; onActivated: Store.openSearchChats() }
    Shortcut {
        sequences: ["Ctrl+Shift+B"]
        onActivated: if (App.currentAgent) agentView.openBtw()
    }
    Shortcut {
        sequences: ["F2"]
        onActivated: if (App.currentAgent && Store.view === "agent") Store.startRename(App.currentAgent.id, "header")
    }
    Shortcut {
        sequences: [StandardKey.ZoomIn, "Ctrl+=", "Ctrl+Shift+="]
        onActivated: Store.zoomIn()
        onActivatedAmbiguously: Store.zoomIn()
    }
    Shortcut {
        sequences: [StandardKey.ZoomOut, "Ctrl+-", "Ctrl+_"]
        onActivated: Store.zoomOut()
        onActivatedAmbiguously: Store.zoomOut()
    }
    Shortcut { sequences: ["Ctrl+0"]; onActivated: Store.zoomReset() }
    // Find in the conversation. Only while an agent's transcript is on screen — the same place as the
    // editor's find, so the muscle memory is right when neither is focused.
    Shortcut {
        sequences: [StandardKey.Find]
        onActivated: { if (Store.view === "agent" && App.currentAgent) agentView.openFind() }
    }
    Shortcut {
        sequences: ["Alt+Up"]
        onActivated: if (Store.view === "agent" && App.currentAgent) agentView.jumpToPrevUser()
    }
    Instantiator {
        model: 9
        delegate: Shortcut {
            required property int index
            sequences: ["Ctrl+" + (index + 1)]
            onActivated: {
                const list = Store.visibleAgents
                if (index < list.length) Store.openAgent(list[index])
            }
        }
    }
}
