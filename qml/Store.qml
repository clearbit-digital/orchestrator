pragma Singleton
import QtQuick
import Orchestrator

// UI-only state shared across the window (navigation, expansion, terminals).
QtObject {
    id: s

    // mission | agent | terminal | workflows | project | experts | backlogs | screenshots | products | goals
    property string view: "agent"
    property bool inspectorVisible: true
    property bool demo: false
    property bool toastsEnabled: true
    property var collapsed: ({})           // agentId -> bool (sidebar tree)
    property var expanded: ({})            // "agentId:itemId" -> bool (transcript cards)
    property string renamingId: ""
    property string renameIn: "header"     // where the inline rename field is shown: header | sidebar
    function startRename(id, where) {
        renameIn = where || "header"
        renamingId = id
    }

    // ---- UI zoom (Ctrl+= / Ctrl+- / Ctrl+0) -------------------------------------
    readonly property var zoomSteps: [0.67, 0.75, 0.8, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0]
    property real uiScale: 1.0
    signal zoomChanged()
    function setZoom(z) {
        const v = Math.max(zoomSteps[0], Math.min(zoomSteps[zoomSteps.length - 1], z))
        if (Math.abs(v - uiScale) < 0.001) return
        uiScale = v
        App.setSetting("ui/scale", v)
        zoomChanged()
    }
    function zoomIn() {
        for (const z of zoomSteps) if (z > uiScale + 0.001) { setZoom(z); return }
    }
    function zoomOut() {
        for (let i = zoomSteps.length - 1; i >= 0; --i) if (zoomSteps[i] < uiScale - 0.001) { setZoom(zoomSteps[i]); return }
    }
    function zoomReset() { setZoom(1.0) }
    function restoreZoom() {
        const z = Number(App.setting("ui/scale", 1.0))
        uiScale = isNaN(z) || z <= 0 ? 1.0 : Math.max(zoomSteps[0], Math.min(zoomSteps[zoomSteps.length - 1], z))
    }

    // ---- side panel widths (dragged on their inner edge) --------------------------
    // Theme holds the defaults; these are what the user last dragged to.
    readonly property int sidebarMinWidth: 200
    readonly property int sidebarMaxWidth: 460
    readonly property int inspectorMinWidth: 280
    readonly property int inspectorMaxWidth: 560
    property int sidebarWidth: Theme.sidebarWidth
    property int inspectorWidth: Theme.inspectorWidth
    property Timer _widthSave: Timer {
        interval: 400
        onTriggered: {
            if (s.demo) return
            App.setSetting("ui/sidebarWidth", s.sidebarWidth)
            App.setSetting("ui/inspectorWidth", s.inspectorWidth)
        }
    }
    function clampWidth(w, def, lo, hi) {
        if (isNaN(w) || w <= 0) w = def
        return Math.round(Math.max(lo, Math.min(hi, w)))
    }
    function setSidebarWidth(w) {
        sidebarWidth = clampWidth(w, Theme.sidebarWidth, sidebarMinWidth, sidebarMaxWidth)
        _widthSave.restart()
    }
    function setInspectorWidth(w) {
        inspectorWidth = clampWidth(w, Theme.inspectorWidth, inspectorMinWidth, inspectorMaxWidth)
        _widthSave.restart()
    }
    function restoreWidths() {
        if (demo) return
        sidebarWidth = clampWidth(Number(App.setting("ui/sidebarWidth", Theme.sidebarWidth)),
                                  Theme.sidebarWidth, sidebarMinWidth, sidebarMaxWidth)
        inspectorWidth = clampWidth(Number(App.setting("ui/inspectorWidth", Theme.inspectorWidth)),
                                    Theme.inspectorWidth, inspectorMinWidth, inspectorMaxWidth)
    }

    // Embedded terminals: {tid, title, program, args (JSON), env (JSON), cwd, agentId, kind, running, exitCode}
    property ListModel terminals: ListModel {}
    property string currentTerminal: ""
    property int _termSeq: 0

    // ---- projects -------------------------------------------------------------------
    // The sidebar shows one project at a time (Store.currentProject) or, in
    // "All projects" mode, every project grouped. A project is the workspace entry
    // (git root) of an agent's root (orchestrator), so teams always stay together.
    property string currentProject: ""
    property bool allProjects: false
    property bool _projectReady: false
    // agents: every agent of the project. backlog: works for a backlog (its own sidebar section);
    // hidden: a backlog agent that has finished — left out of the sidebar, reachable from the Backlogs page.
    property var projects: []              // [{path, name, pinned, agents: [{agent, depth, backlog, hidden}]}]
    property string _projectsSig: ""
    property int agentsRev: 0
    property int tiersRev: 0
    property int spawnRev: 0

    property Connections _agentsWatch: Connections {
        target: App.agents
        function onCountChanged() { s.agentsRev++; Qt.callLater(s.rebuildProjects) }
        function onModelReset() { s.agentsRev++; Qt.callLater(s.rebuildProjects) }
        function onDataChanged() { Qt.callLater(s.rebuildProjects) }   // a backlog agent finishing leaves the sidebar
    }
    property Connections _workspaceWatch: Connections {
        target: App.workspace
        function onProjectsChanged() { Qt.callLater(s.rebuildProjects) }
    }
    property Connections _backlogsWatch: Connections {
        target: App.backlogs
        function onBacklogsChanged() { Qt.callLater(s.rebuildProjects) }
    }
    property Connections _appWatch: Connections {
        target: App
        function onCurrentAgentChanged() { s.followAgent(App.currentAgent); Qt.callLater(s.rebuildProjects) }
        function onFavouriteModelsChanged() { s.favRev++ }
        function onModelTiersChanged() { s.tiersRev++ }
    }
    property Connections _spawnWatch: Connections {
        target: App.spawnQueue
        function onCountChanged() { s.spawnRev++ }
        function onPendingChanged() { s.spawnRev++ }
        function onDataChanged() { s.spawnRev++ }
    }
    readonly property int pendingSpawnsTotal: {
        spawnRev
        return App.spawnQueue ? App.spawnQueue.pendingFor("") : 0
    }

    function rootOf(a) {
        let r = a
        for (let guard = 0; r && r.parentId !== "" && guard < 16; ++guard) {
            const p = App.agentById(r.parentId)
            if (!p) break
            r = p
        }
        return r
    }
    function projectPathOf(a) {
        if (!a) return ""
        const r = rootOf(a)
        return r.projectPath || r.cwd || ""
    }
    function projectName(path) { return App.boxes.nameFor(path) || Ui.fileName(path) || App.shortenPath(path) || "~" } // a box's private folder is ".../files"
    // live workspace entry {path, name, isGit, branch, agentCount, busyCount, waitingCount, hasContext, pinned}
    function workspaceProject(path) {
        const list = App.workspace ? App.workspace.projects : []
        for (const p of list) if (p.path === path) return p
        return null
    }

    // Rebuilt imperatively and only replaced when the structure changes, so the
    // sidebar doesn't recreate its rows every time a project's counters tick.
    function rebuildProjects() {
        const ws = App.workspace ? App.workspace.projects : []
        const groups = []
        const byPath = {}
        const add = (path, name, pinned) => {
            byPath[path] = groups.length
            groups.push({ path: path, name: name || s.projectName(path), pinned: pinned, agents: [] })
        }
        for (const p of ws) if (p.pinned) add(p.path, p.name, true)
        for (const p of ws) if (!p.pinned) add(p.path, p.name, false)
        const pathOf = {}
        const inBacklog = {}
        const running = App.backlogs ? App.backlogs.runningAgentIds : []
        const cur = App.currentAgent
        for (let i = 0; i < App.agents.count; ++i) {
            const a = App.agents.at(i)
            if (a.role === "helper") continue          // lives under "Ask Orchestrator", not in a project
            const path = a.parentId !== "" && pathOf[a.parentId] !== undefined ? pathOf[a.parentId] : (a.projectPath || a.cwd || "")
            pathOf[a.id] = path
            if (byPath[path] === undefined) add(path, "", false)
            let depth = 0
            for (let p = a.parentId, guard = 0; p !== "" && guard < 16; ++guard) {
                const pa = App.agentById(p)
                if (!pa) break
                depth++
                p = pa.parentId
            }
            const backlog = a.backlogId !== "" || inBacklog[a.parentId] === true
            inBacklog[a.id] = backlog
            // finished: no item running, not working, nothing waiting on you (the open one stays until you leave it)
            const hidden = backlog && a !== cur && running.indexOf(a.id) < 0 && !a.busy
                           && a.pendingPermissions === 0 && a.pendingSpawns === 0
            groups[byPath[path]].agents.push({ agent: a, depth: depth, backlog: backlog, hidden: hidden })
        }
        // workspace entries that only exist because of the helper agent
        for (let i = groups.length - 1; i >= 0; --i)
            if (groups[i].agents.length === 0 && !groups[i].pinned) groups.splice(i, 1)
        const sig = JSON.stringify(groups.map(g => [g.path, g.name, g.pinned,
                                                    g.agents.map(e => e.agent.id + ":" + e.depth + (e.backlog ? "b" : "") + (e.hidden ? "h" : ""))]))
        if (sig !== _projectsSig) {
            _projectsSig = sig
            projects = groups
        }
        if (_projectReady) ensureProject()
    }

    readonly property var currentGroup: {
        for (const g of projects) if (g.path === currentProject) return g
        return null
    }
    readonly property string currentProjectName: currentProject !== "" ? (currentGroup ? currentGroup.name : projectName(currentProject)) : "No project"

    // Backlog agents get their own collapsible sidebar section (closed by default; the open agent stays listed).
    readonly property bool backlogSectionOpen: isCollapsed("nav:backlog-open")
    function sidebarBacklogEntries(g) { return g ? g.agents.filter(e => e.backlog && !e.hidden) : [] }

    // all agents in project order, and the ones currently listed in the sidebar, in its order (Ctrl+1…9)
    readonly property var orderedAgents: {
        const out = []
        for (const g of projects) for (const e of g.agents) out.push(e.agent)
        return out
    }
    readonly property var visibleAgents: {
        const out = []
        const cur = App.currentAgent
        for (const g of (allProjects ? projects : currentGroup ? [currentGroup] : [])) {
            for (const e of g.agents) if (!e.backlog) out.push(e.agent)
            for (const e of sidebarBacklogEntries(g)) if (backlogSectionOpen || e.agent === cur) out.push(e.agent)
        }
        return out
    }
    function projectOf(agent) {
        for (const g of projects) for (const e of g.agents) if (e.agent === agent) return g
        return null
    }

    // ---- "Ask Orchestrator" help agent ------------------------------------------------
    readonly property var helper: {
        agentsRev
        for (let i = 0; i < App.agents.count; ++i)
            if (App.agents.at(i).role === "helper") return App.agents.at(i)
        return null
    }
    function openHelper() {
        const a = helper || App.openHelper()   // starts it on first use
        if (a) openAgent(a)
    }

    // ---- Claude usage forecast ------------------------------------------------------
    property var forecastOverride: null      // dev previews only (--view usage-use)
    readonly property var forecast: forecastOverride ? forecastOverride
                                    : (App.usageForecast ? (App.usageForecast.forecast || ({})) : ({}))
    function usageColor(status) {
        return status === "use" ? Theme.success : status === "conserve" ? Theme.warning : Theme.textMuted
    }
    // ---- Claude accounts (Settings → Logins) ----------------------------------------
    readonly property bool multiClaude: App.claudeAccounts.accounts.length > 1
    function claudeAccount(id) {
        const all = App.claudeAccounts.accounts
        for (let i = 0; i < all.length; ++i) if (all[i].id === id) return all[i]
        return null
    }
    function claudeAccountName(id) { const a = claudeAccount(id); return a ? a.name : "" }
    // One line about an account's usage: limited, else its windows (as last reported)
    function resetsIn(d) {
        if (!Fmt.valid(d)) return ""
        const mins = Math.max(0, Math.round((new Date(d).getTime() - Fmt.now.getTime()) / 60000))
        if (mins < 60) return mins + "m"
        if (mins < 48 * 60) return Math.floor(mins / 60) + "h " + (mins % 60) + "m"
        return Math.floor(mins / 1440) + "d " + Math.floor(mins % 1440 / 60) + "h"
    }

    function claudeAccountUsageText(a) {
        if (!a) return ""
        const parts = []
        if (a.limited) parts.push("Limited · resets " + Fmt.time(a.limitedUntil))
        const win = (label, pct, at) => {
            if (pct === undefined) return
            const r = resetsIn(at)
            parts.push(label + " " + Math.round(pct * 100) + "%" + (r ? " (resets in " + r + ")" : ""))
        }
        win("5-hour", a.fiveHour, a.fiveHourResetsAt)
        win("weekly", a.sevenDay, a.sevenDayResetsAt)
        return parts.length ? parts.join(" · ") : "No usage reported yet"
    }
    function resetCountdown(d) {
        if (!Fmt.valid(d)) return ""
        const mins = Math.max(0, (new Date(d).getTime() - Fmt.now.getTime()) / 60000)
        if (mins < 60) return "resets in " + Math.round(mins) + " min"
        const h = mins / 60
        if (h < 24) return "resets in " + Math.floor(h) + " h " + Math.round(mins % 60) + " min"
        return "resets " + Qt.formatDateTime(new Date(d), "ddd HH:mm") + " (" + Math.round(h / 24 * 10) / 10 + " days)"
    }
    function relativeFuture(d) {
        if (!Fmt.valid(d)) return ""
        const h = (new Date(d).getTime() - Fmt.now.getTime()) / 3600000
        if (h < 1) return "in " + Math.max(1, Math.round(h * 60)) + " min"
        if (h < 24) return "in " + Math.round(h) + " h"
        return Qt.formatDateTime(new Date(d), "ddd HH:mm")
    }
    // The window worth acting on ("use" first, weekly preferred): {key, label, w}
    readonly property var usageOpportunity: {
        const f = forecast || {}
        if (f.status !== "use") return null
        for (const k of ["sevenDay", "fiveHour"]) {
            const w = f[k]
            if (w && w.status === "use") return { key: k, label: k === "sevenDay" ? "weekly" : "5-hour", w: w }
        }
        return null
    }
    // Best Claude model by tier (for "use it" quick actions)
    function topClaudeModel() {
        const list = App.tieredModels("claude")
        return list.length > 0 ? list[0].model : ""
    }
    signal newBacklogRequested(string path)
    signal usagePopoverRequested()
    signal powerPopoverRequested()
    property string pendingEngine: ""
    property string pendingModel: ""

    // permission requests + approvals across all agents (reactive on each agent's count)
    readonly property int pendingPermissionsTotal: {
        agentsRev
        let n = 0
        for (let i = 0; i < App.agents.count; ++i) n += App.agents.at(i).pendingPermissions
        return n
    }

    // ---- attention ------------------------------------------------------------------
    function needsYou(a) {
        return a.status === "waiting" || a.status === "error" || a.pendingPermissions > 0 || a.pendingSpawns > 0
    }
    // path -> number of agents waiting on the user (reactive on agent state)
    readonly property var attention: {
        const m = {}
        for (const g of projects) {
            let n = 0
            for (const e of g.agents) if (!e.hidden && needsYou(e.agent)) n++
            m[g.path] = n
        }
        return m
    }
    readonly property var otherProjectsNeedingYou: projects.filter(g => g.path !== currentProject && (attention[g.path] || 0) > 0)
    function busyIn(path) {
        for (const g of projects) if (g.path === path) return g.agents.filter(e => e.agent.busy && e.agent.status !== "waiting").length
        return 0
    }

    // The agent to show when a project is opened: one that needs you, else the most recent
    // (of the ones in the sidebar — finished backlog agents only when there's nothing else).
    function bestAgentIn(path) {
        let best = null
        for (const g of projects) {
            if (g.path !== path) continue
            const listed = g.agents.filter(e => !e.hidden)
            for (const e of (listed.length > 0 ? listed : g.agents)) {
                const a = e.agent
                if (!best) { best = a; continue }
                const an = needsYou(a), bn = needsYou(best)
                if (an !== bn) { if (an) best = a; continue }
                if (Fmt.valid(a.lastActivity) && (!Fmt.valid(best.lastActivity) || a.lastActivity > best.lastActivity)) best = a
            }
        }
        return best
    }

    // ---- where the window was left (ui/view, ui/agent) -------------------------------
    // Pages that mean something without any state: the agent page depends on the agent, the
    // terminal page on a terminal that isn't there after a restart.
    readonly property var resumableViews: ["mission", "agent", "workflows", "experts", "backlogs",
                                           "screenshots", "products", "goals", "project"]
    function saveView() {
        if (demo || resumableViews.indexOf(view) < 0) return
        App.setSetting("ui/view", view)
        App.setSetting("ui/agent", App.currentAgent ? App.currentAgent.id : "")
    }
    // Puts the saved agent back, if it is still there. Returns false when there is nothing to
    // restore, so the caller can fall back to its default page.
    function restoreView() {
        if (demo) return false
        const a = App.agentById(String(App.setting("ui/agent", "") || ""))
        if (a) {
            App.currentAgent = a
            view = "agent"
            return true
        }
        const v = String(App.setting("ui/view", "") || "")
        if (v !== "" && v !== "agent" && resumableViews.indexOf(v) >= 0) { view = v; return true }
        return false
    }

    // ---- selection ----------------------------------------------------------------
    signal projectSwitcherRequested()
    signal projectContextRequested(string path)
    signal boxRequested(string path)
    signal addProjectRequested()       // "Add project…" with basebox: pick or create a box (AddProjectDialog)   // a basebox box for a project folder (NewBoxDialog)
    signal workflowDraftRequested(string path)

    // (a sidebar selection only makes sense for the list it was made in)
    onCurrentProjectChanged: { setAgentSelectMode(false); if (_projectReady && !demo) App.setSetting("ui/currentProject", currentProject) }
    onAllProjectsChanged: { setAgentSelectMode(false); if (_projectReady && !demo) App.setSetting("ui/allProjects", allProjects) }

    // Called once from Main after the window is created.
    function initProjects() {
        const flag = demo ? false : App.setting("ui/allProjects", false)
        allProjects = flag === true || flag === "true"
        const saved = demo ? "" : String(App.setting("ui/currentProject", "") || "")
        rebuildProjects()
        currentProject = App.currentAgent && App.currentAgent.role !== "helper" ? projectPathOf(App.currentAgent) : saved
        _projectReady = true
        ensureProject()
    }
    // Keep the selection valid: a saved project with no agents that isn't pinned falls
    // back to the project of the most recently active agent.
    function ensureProject() {
        if (projects.length === 0) return
        if (currentProject !== "" && projects.some(g => g.path === currentProject)) return
        let best = null
        for (let i = 0; i < App.agents.count; ++i) {
            const a = App.agents.at(i)
            if (a.role === "helper") continue
            if (!best || (Fmt.valid(a.lastActivity) && (!Fmt.valid(best.lastActivity) || a.lastActivity > best.lastActivity))) best = a
        }
        currentProject = best ? projectPathOf(best) : projects[0].path
    }
    // Any agent selection (sidebar, palette, Mission Control, toasts, creation) moves the
    // sidebar to that agent's project.
    function followAgent(a) {
        if (!a || a.role === "helper") return
        const p = projectPathOf(a)
        if (p !== "" && p !== currentProject) currentProject = p
    }
    // Switcher: show this project in the sidebar and keep the main area in step.
    function selectProject(path) {
        allProjects = false
        if (path === "") return
        currentProject = path
        if (view === "agent") {
            const cur = App.currentAgent
            if (!cur || projectPathOf(cur) !== path) {
                const best = bestAgentIn(path)
                if (best) App.currentAgent = best
                else view = "project"
            }
        }
    }
    function showAllProjects() { allProjects = true }
    function openProject(path) {
        if (path) currentProject = path
        view = "project"
    }
    function openWorkflows()   { view = "workflows" }
    function openExperts()     { view = "experts" }
    function openBacklogs()    { view = "backlogs" }
    function openScreenshots() { view = "screenshots" }
    function openProducts()    { view = "products" }
    function openGoals()       { view = "goals" }
    // the Code map page's project ("" = the current project)
    property string codeMapProject: ""
    property string codeMapSelect: ""      // a file to select once the map has it (consumed by the page)
    function openCodeMap(project, file) { if (project) codeMapProject = project; if (file) codeMapSelect = file; view = "codemap" }
    // pages under "Library" in the sidebar
    readonly property var libraryViews: ["workflows", "experts", "products", "screenshots", "codemap", "cost"]

    // inspector tab requested from elsewhere (e.g. the header goal chip)
    property string inspectorTab: ""
    signal inspectorTabRequested(string tab)
    function showInspectorTab(tab) {
        inspectorVisible = true
        inspectorTabRequested(tab)
    }
    function draftWorkflow(path) {
        view = "workflows"
        workflowDraftRequested(path || currentProject)
    }
    // Per-project defaults for new agents (Project context → Defaults for new agents), used by the
    // "make default" items in the model / effort pickers. Reads App.workspace.projects so bindings refresh on save.
    function projectDefaultsFor(path) {
        App.workspace.projects
        return path ? (App.workspace.projectDefaults(path) || ({})) : ({})
    }
    function projectNameFor(path) {
        const root = path ? App.workspace.projectFor(path) : ""
        return root === "" ? "" : root.split("/").pop()
    }
    // Save engine/model/effort as the project default for `path`. Keeps the other saved defaults when the engine
    // is unchanged; a new model drops a saved effort it can't do.
    function makeProjectDefault(path, engine, patch) {
        const cur = projectDefaultsFor(path)
        const same = cur.engine === engine
        const d = { engine: engine, model: same ? (cur.model || "") : "", effort: same ? (cur.effort || "") : "",
                    permissionMode: same ? (cur.permissionMode || "") : "" }
        if (cur.capabilities !== undefined) d.capabilities = cur.capabilities // not tied to the engine: keep the saved MCP / skills choice
        for (const k in patch) d[k] = patch[k]
        if (patch.effort === undefined && d.effort !== "" && App.effortLevels(engine, d.model).indexOf(d.effort) < 0) d.effort = ""
        App.workspace.setProjectDefaults(path, d)
        const parts = []
        if (patch.model !== undefined) parts.push(patch.model === "" ? "engine default model" : patch.model)
        if (patch.effort !== undefined) parts.push(Theme.effortLabel(patch.effort) + " effort")
        toast("Default saved", parts.join(", ") + " for new agents in " + projectNameFor(path), "", "success")
    }

    // Jump to the next other project that needs the user (sidebar hint line).
    function jumpToAttention() {
        const list = otherProjectsNeedingYou
        if (list.length === 0) return
        const g = list[0]
        currentProject = g.path
        allProjects = false
        const best = bestAgentIn(g.path)
        if (best) openAgent(best)
    }

    // bumped by App.favouriteModelsChanged (and by editors that change favourites)
    property int favRev: 0
    property string settingsTab: "general"
    function openSettings(tab) {
        settingsTab = tab || "general"
        settingsRequested()
    }

    // New-agent dialog prefill: directory (defaults to the current project), workflow, role, expert
    property string pendingCwd: ""
    property string pendingWorkflowId: ""
    property string pendingRole: ""
    property string pendingExpertId: ""
    function requestNewAgent(cwd) {
        pendingCwd = cwd || currentProject || ""
        newAgentRequested()
    }

    signal dispatchRequested(var agent)
    // Links in agent output: web links open directly; anything else (file://, custom schemes) asks
    // first (Main's linkDialog), since a prompt-injected agent can plant such a link.
    signal externalLinkRequested(string url)
    function openLink(url) {
        if (Ui.isWebLink(url)) Qt.openUrlExternally(url)
        else externalLinkRequested(url)
    }
    // Rewind to before one of your messages (RewindDialog), and put text back into an agent's composer.
    signal rewindRequested(var agent, string itemId, string text)
    signal composerFillRequested(string agentId, string text)
    signal screenshotsRequested(var agent)
    // Full-window view of an image file an agent looked at (Read tool card → lightbox in Main).
    signal imageViewRequested(var agent, string path, var when, bool inBox) // inBox: the path is where the agent's box sees it
    signal newAgentRequested()
    signal grabRequested()
    signal settingsRequested()
    signal paletteRequested()
    signal removeRequested(var agent)
    signal removeManyRequested(var agents)
    // Sidebar multi-select (pick several agents, then remove them together).
    property bool agentSelectMode: false
    property var selectedAgentIds: []
    function setAgentSelectMode(on) { agentSelectMode = on; selectedAgentIds = [] }
    function toggleAgentSelected(id) {
        selectedAgentIds = selectedAgentIds.indexOf(id) >= 0 ? selectedAgentIds.filter(x => x !== id) : selectedAgentIds.concat([id])
    }
    function removeSelectedAgents() {
        const list = selectedAgentIds.map(id => App.agentById(id)).filter(a => a)
        setAgentSelectMode(false)
        if (list.length > 0) removeManyRequested(list)
    }
    // Every stopped agent in the sidebar's scope (this project, or all of them), for "Clear stopped".
    readonly property var stoppedAgents: {
        agentsRev
        const out = []
        for (const g of (allProjects ? projects : currentGroup ? [currentGroup] : []))
            for (const e of g.agents) if (e.agent.status === "stopped") out.push(e.agent)
        return out
    }
    function removeStoppedAgents() {
        if (stoppedAgents.length > 0) removeManyRequested(stoppedAgents)
    }
    signal openInTerminalRequested(var agent)
    signal toast(string title, string body, string agentId, string level)

    // Copy / export a slice of a transcript as markdown (text selection can't cross messages, so
    // this is how a conversation leaves the app). fromRow/toRow are transcript rows; toRow -1 = the end.
    function transcriptMarkdown(agent, fromRow, toRow) {
        if (!agent || !agent.transcript)
            return ""
        return agent.transcript.toMarkdown(fromRow || 0, toRow === undefined ? -1 : toRow)
    }
    function copyTranscript(agent, fromRow, toRow, what) {
        const md = transcriptMarkdown(agent, fromRow, toRow)
        if (md.trim() === "") {
            toast("Nothing to copy", "This agent has no messages here yet.", agent ? agent.id : "", "info")
            return
        }
        App.copyToClipboard(md)
        toast(what || "Copied", md.split("\n").length + " lines of markdown", agent ? agent.id : "", "success")
    }
    // The turn a row belongs to: your message plus everything the assistant said until your next one.
    function copyTurn(agent, row) {
        if (!agent)
            return
        copyTranscript(agent, row, agent.transcript.turnEnd(row), "Turn copied")
    }
    function copyFromHere(agent, row) {
        copyTranscript(agent, row, -1, "Copied from here")
    }
    function copyConversation(agent) {
        copyTranscript(agent, 0, -1, "Conversation copied")
    }
    function exportConversation(agent) {
        if (agent && agent.transcript)
            exportRequested(agent, transcriptMarkdown(agent, 0, -1))
    }
    // "agent-<id>-<date>.md"
    function exportFileName(agent) {
        const d = new Date()
        const pad = n => (n < 10 ? "0" : "") + n
        return "agent-" + (agent ? agent.id : "conversation") + "-" + d.getFullYear() + "-" + pad(d.getMonth() + 1) + "-" + pad(d.getDate()) + ".md"
    }
    signal exportRequested(var agent, string markdown)

    function openAgent(a) {
        if (!a) return
        App.currentAgent = a
        view = "agent"
    }
    function openAgentId(id) { openAgent(App.agentById(id)) }
    function openMission() { view = "mission" }

    // ---- navigation history (the toolbar's back / forward buttons) ------------------------------------
    property var navStack: []
    property int navPos: -1
    property bool navBusy: false
    readonly property bool canGoBack: navPos > 0
    readonly property bool canGoForward: navPos >= 0 && navPos < navStack.length - 1
    // Called after every view or current-agent change; a step taken by navGo() isn't recorded again.
    function navRecord() {
        if (navBusy) return
        const id = view === "agent" && App.currentAgent ? App.currentAgent.id : ""
        const cur = navStack[navPos]
        if (cur && cur.view === view && cur.agent === id) return
        navStack = navStack.slice(0, navPos + 1).concat([{ view: view, agent: id }]).slice(-50)
        navPos = navStack.length - 1
    }
    function navGo(d) {
        const i = navPos + d
        if (i < 0 || i >= navStack.length) return
        navBusy = true
        navPos = i
        const e = navStack[i]
        if (e.agent !== "") { const a = App.agentById(e.agent); if (a) App.currentAgent = a }
        view = e.view
        navBusy = false
    }
    function openSearchChats() { view = "searchchats" }
    function openCost() { view = "cost" }
    // Opens an agent with `row` of its transcript in view (a hit of Search all chats); AgentView does the scrolling.
    signal jumpToRowRequested(string agentId, int row)
    function openAgentAt(id, row) { openAgentId(id); jumpToRowRequested(id, row) }

    function isCollapsed(id) { return collapsed[id] === true }
    function toggleCollapsed(id) {
        const c = Object.assign({}, collapsed)
        c[id] = !c[id]
        collapsed = c
    }

    function isExpanded(key, def) { return expanded[key] === undefined ? def : expanded[key] }
    function setExpanded(key, v) {
        const e = Object.assign({}, expanded)
        e[key] = v
        expanded = e
    }

    // ---- terminals ----------------------------------------------------------
    function openTerminal(opts) {
        _termSeq++
        const tid = "t" + _termSeq
        terminals.append({
            tid: tid,
            title: opts.title || "Terminal",
            program: opts.program || "",
            args: JSON.stringify(opts.args || []),
            env: JSON.stringify(opts.env || App.terminalEnvironment()),
            cwd: opts.cwd || "",
            agentId: opts.agentId || "",
            kind: opts.kind || "shell",
            running: true,
            exitCode: 0
        })
        currentTerminal = tid
        view = "terminal"
        return tid
    }
    function openShell() {
        const cwd = App.currentAgent && view === "agent" ? App.currentAgent.cwd : (currentProject || App.defaultCwd)
        return openTerminal({ title: "Shell", program: "", args: [], cwd: cwd, kind: "shell" })
    }
    function terminalIndex(tid) {
        for (let i = 0; i < terminals.count; ++i)
            if (terminals.get(i).tid === tid) return i
        return -1
    }
    function showTerminal(tid) {
        currentTerminal = tid
        view = "terminal"
    }
    function closeTerminal(tid) {
        const i = terminalIndex(tid)
        if (i < 0) return
        terminals.remove(i)
        if (currentTerminal === tid) {
            if (terminals.count > 0) {
                currentTerminal = terminals.get(Math.min(i, terminals.count - 1)).tid
            } else {
                currentTerminal = ""
                if (view === "terminal") view = App.currentAgent ? "agent" : "mission"
            }
        }
    }
    function markTerminalExited(tid, code) {
        const i = terminalIndex(tid)
        if (i < 0) return
        terminals.setProperty(i, "running", false)
        terminals.setProperty(i, "exitCode", code)
    }
}
