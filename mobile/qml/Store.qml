pragma Singleton
import QtQuick
import OrchestratorMobile

// What every screen shows and does, behind one API: the server's state (Link.app, the mirror of the
// desktop's orchestrator-server) or, in demo mode, the sample data in Mock.qml.
//
// Agents are the server's Agent objects (or mock objects with the same property names). The lists
// below are rebuilt when the server reports a change, but only replaced (and `rev` bumped) when
// what they contain changed, so list views keep their scroll position and half-typed answers while
// agents stream. Per-agent fields (status, cost, unread…) bind to the agent objects directly; in
// demo mode they follow `rev`, so bindings read them as `(Store.rev, agent.status)`.
QtObject {
    id: s

    readonly property bool live: !Link.demo
    // the server's App (AppController): null in demo mode and before the first connection
    readonly property var app: live ? Link.app : null

    property int rev: 0
    property string project: ""            // "" = all projects

    property var agents: []
    // inbox items: {id, type: permission|plan|ask|question|spawn|approval, agentId, when, …}
    property var attention: []
    property var comms: []                 // {id, from, to, kind, text, when, open}
    property var projects: []              // {path, name, letter, color, branch, display}
    property var goals: []
    property var backlogs: []
    property var resumableNames: []        // agents from last time that can be resumed
    property var workflows: []             // {id, name, description, body, builtin}
    property var experts: []               // {id, name, description, skills: [name]}
    property var products: []              // {id, name, description, subprojects: [{name, path, platform}]}
    property var liveSessions: []          // terminal sessions on the computer that can be grabbed
    property var recentSessions: []        // saved transcripts that can be resumed

    readonly property var connection: ({
        host: live ? Link.serverName : "sample data",
        state: live ? Link.state : "demo",
        latencyMs: Link.latencyMs,
        message: Link.message
    })

    // ---- queries ------------------------------------------------------------------------------
    function projectOf(path) {
        for (const p of projects) if (p.path === path) return p
        return null
    }
    function currentProjectName() { const p = projectOf(project); return p ? p.name : "All projects" }
    function projectName(path) { const p = projectOf(path); return p ? p.name : (path || "").replace(/\/+$/, "").replace(/^.*\//, "") }

    function agent(id) {
        if (!id) return null
        if (!live) return Mock.agent(id)
        return app ? app.agentById(id) : null
    }
    function agentByName(name) {
        for (const a of agents) if (a.name === name) return a
        return null
    }
    // an agent's project: its team lead's (workers may run in a worktree elsewhere)
    function pathOf(a) {
        if (!a) return ""
        let r = a
        for (let guard = 0; r.parentId && guard < 16; ++guard) {
            const p = agent(r.parentId)
            if (!p) break
            r = p
        }
        return r.projectPath || r.cwd || ""
    }
    function inProject(a) { return project === "" || pathOf(a) === project }
    function children(id, _rev) { return agents.filter(a => a.parentId === id) }

    function matches(a, filter) {
        switch (filter) {
        case "busy": return a.status === "busy" || a.status === "starting"
        case "waiting": return a.status === "waiting" || a.pendingPermissions > 0
        case "idle": return a.status === "idle"
        case "stopped": return a.status === "stopped" || a.status === "error"
        default: return true
        }
    }

    // Tree order: each top-level agent followed by its workers (depth 1). With a filter, a worker
    // that matches keeps its parent visible (dimmed by the view) so the team context stays.
    function agentRows(filter, _rev) {
        const rows = []
        const ids = {}
        for (const a of agents) ids[a.id] = true
        for (const a of agents) {
            if ((a.parentId !== "" && ids[a.parentId]) || !inProject(a)) continue
            const all = descendants(a.id)
            const kids = all.filter(k => matches(k, filter))
            const self = matches(a, filter)
            if (!self && kids.length === 0) continue
            rows.push({ agent: a, depth: 0, context: !self, last: false, hasKids: all.length > 0 })
            kids.forEach((k, i) => rows.push({ agent: k, depth: 1, context: false, last: i === kids.length - 1, hasKids: false }))
        }
        return rows
    }
    // workers, and their workers (shown one level deep on the phone)
    function descendants(id) {
        const out = []
        const walk = (pid, depth) => {
            if (depth > 8) return
            for (const a of agents) if (a.parentId === pid) { out.push(a); walk(a.id, depth + 1) }
        }
        walk(id, 0)
        return out
    }
    function counts(_rev) {
        const c = { all: 0, busy: 0, waiting: 0, idle: 0, stopped: 0, cost: 0 }
        for (const a of agents) {
            if (!inProject(a)) continue
            c.all++
            c.cost += a.costUsd
            for (const f of ["busy", "waiting", "idle", "stopped"]) if (matches(a, f)) c[f]++
        }
        return c
    }
    function unreadTotal(_rev) {
        let n = 0
        for (const a of agents) if (inProject(a)) n += a.unreadCount
        return n
    }
    function finishedAgents(_rev) { return agents.filter(a => inProject(a) && a.status === "idle" && a.unreadCount > 0) }

    function attentionItems(_rev) { return attention.filter(i => inProject(agent(i.agentId))) }
    function attentionElsewhere(_rev) { return project === "" ? 0 : attention.length - attentionItems().length }
    function attentionByRequest(requestId) {
        if (!requestId) return null
        for (const i of attention) if (i.requestId === requestId) return i
        return null
    }
    function attentionFor(agentId, _rev) { return attention.filter(i => i.agentId === agentId) }
    function attentionCountIn(path, _rev) { return attention.filter(i => path === "" || pathOf(agent(i.agentId)) === path).length }
    function agentCountIn(path, _rev) { return agents.filter(a => path === "" || pathOf(a) === path).length }

    function commsItems(filter, _rev) {
        return comms.filter(c => {
            const from = agentByName(c.from)
            if (from && !inProject(from)) return false
            if (filter === "questions") return c.kind === "question"
            if (filter === "open") return c.open
            return true
        })
    }

    // A transcript row's request, as far as this phone knows: answered here but not sent yet
    // (Undo is still possible) shows as answered already.
    function requestState(requestId, state, _rev) {
        return _optimistic[requestId] || state
    }

    // Choices for the model / mode / effort sheets: [{value, label?, hint?}]
    function modelsFor(engine) {
        if (live && app) {
            // two round trips to the server, not one per model
            const tiers = {}
            for (const t of app.tieredModels(engine)) if (t && t.model) tiers[t.model] = t.tier || ""
            return app.modelsFor(engine).map(m => {
                const tier = tiers[m] || ""
                const bits = []
                if (m !== "") bits.push(tier ? tier.charAt(0).toUpperCase() + tier.slice(1) + " tier" : "")
                if (m !== "" && app.isFreeModel && app.isFreeModel(engine, m)) bits.push("Free")
                return { value: m, hint: bits.filter(x => x !== "").join(" · ") }
            })
        }
        if (engine === "cmd")
            return [{ value: "deepseek/deepseek-v4-pro", hint: "Strong coder, cheap" }, { value: "moonshotai/kimi-k3", hint: "Long context" },
                    { value: "stealth/space-bunny-alpha", hint: "Free" }]
        if (engine === "codex")
            return [{ value: "gpt-5.4", hint: "Default" }, { value: "gpt-5.4-mini", hint: "Faster" }, { value: "gpt-5.3-codex", hint: "Code" }]
        return [{ value: "opus", hint: "Most capable" }, { value: "sonnet", hint: "Fast and capable" }, { value: "haiku", hint: "Fastest, cheapest" }]
    }
    function modesFor(engine) {
        if (live && app) return app.permissionModesFor(engine)
        if (engine === "cmd") return ["ask", "accept-edits", "plan", "yolo"]
        if (engine === "codex") return ["untrusted", "on-failure", "on-request", "plan", "bypass"]
        if (engine === "opencode") return ["allow", "plan"]
        return ["default", "acceptEdits", "auto", "plan", "bypassPermissions"]
    }
    function effortsFor(engine, model) {
        if (live && app) return app.effortLevels(engine, model || "")
        return ["low", "medium", "high", "xhigh", "max"]
    }
    function defaultModel(engine, role) {
        const list = modelsFor(engine)
        if (role === "orchestrator" && engine === "claude" && list.some(m => m.value === "opus")) return "opus"
        if (engine === "claude" && list.some(m => m.value === "sonnet")) return "sonnet"
        return list.length > 0 ? list[0].value : ""
    }
    function defaultMode(engine, role) {
        if (live && app) return app.defaultPermissionMode(engine, role || "standalone")
        if (engine === "codex") return role === "worker" ? "on-failure" : "untrusted"
        if (engine === "opencode") return "allow"
        return engine === "cmd" ? "accept-edits" : "acceptEdits"
    }

    // ---- usage ------------------------------------------------------------------------------
    readonly property var usage: {
        if (!live) return Mock.usage
        const empty = { used: 0, projected: 0, resets: "" }
        if (!app) return { status: "unknown", message: "", fiveHour: empty, sevenDay: empty, cmd: { plan: "", used: 0, requests: 0, renewsIn: 0 },
                           spendToday: 0, tokensToday: 0, hasClaude: false, hasCmd: false }
        const f = app.usageForecast ? (app.usageForecast.forecast || {}) : {}
        const c = app.cmdUsage ? (app.cmdUsage.usage || {}) : {}
        const cu = app.claudeUsage || {}
        const win = (w, long) => w ? { used: w.used || 0, projected: w.projected || w.used || 0,
                                       resets: w.resetsAt ? Qt.formatDateTime(new Date(w.resetsAt), long ? "ddd HH:mm" : "HH:mm") : "" } : empty
        let tokens = 0
        for (const a of agents) tokens += a.inputTokens + a.outputTokens
        return {
            status: f.status || "unknown",
            message: f.message || "",
            fiveHour: win(f.fiveHour, false),
            sevenDay: win(f.sevenDay, true),
            cmd: { plan: c.plan || "", used: (c.usedPercent || 0) / 100, requests: c.requestsThisMonth || 0, renewsIn: c.daysToRenew || 0 },
            spendToday: app.totalCostUsd,
            tokensToday: tokens,
            hasClaude: f.fiveHour !== undefined || f.sevenDay !== undefined,
            hasCmd: c.usedPercent !== undefined,
            // Claude's 5-hour limit and lower priority (Claude Code's /low-priority, for every Claude agent)
            sessionLimited: cu.sessionLimited === true,
            limitResets: cu.limitResetsAt ? Qt.formatTime(new Date(cu.limitResetsAt), "HH:mm") : "",
            lowPriority: app.claudeLowPriority === true,
            lowPriorityUntil: app.claudeLowPriority ? Qt.formatTime(new Date(app.claudeLowPriorityUntil), "HH:mm") : ""
        }
    }
    // Settings kept on the computer (App.setting). In demo mode they live in memory.
    property int _demoSettingsRev: 0
    property var _demoSettings: ({})
    readonly property int settingsRev: live ? (app ? app.settingsRev : 0) : _demoSettingsRev
    function setting(key, def) {
        if (live) return app ? app.setting(key, def) : def
        const v = _demoSettings[key]
        return v === undefined ? def : v
    }
    function setSetting(key, value) {
        if (live) { if (app) app.setSetting(key, value); return }
        _demoSettings[key] = value
        _demoSettingsRev++
    }
    // What agents may change without asking: [{id, label, description, policy: ask|allow|deny, defaultPolicy}]
    readonly property var approvalPolicies: live ? (app && app.approvals ? app.approvals.policies : []) : Mock.approvals
    function setApprovalPolicy(id, policy) {
        if (!live) { Mock.approvals = Mock.approvals.map(p => p.id === id ? Object.assign({}, p, { policy: policy }) : p); return }
        if (app && app.approvals) app.approvals.setPolicy(id, policy)
    }
    function setClaudeLowPriority(on) {
        if (live && app) app.setClaudeLowPriority(on)
    }

    // Screenshots agents saved on the computer, newest first (projectPath "" = all):
    // [{path, fileName, caption, agentName, projectPath, createdAt}]. The files stay on the computer: the
    // server sends a scaled copy as a data URL, which is kept for the thumbnails.
    function screenshots(projectPath) {
        if (!live) return Mock.screenshots.filter(x => !projectPath || x.projectPath === projectPath)
        return app && app.workspace ? app.workspace.screenshots(projectPath || "") : []
    }
    property var _previews: ({})
    function screenshotPreview(path, maxEdge, done) {
        const key = path + "@" + maxEdge
        if (_previews[key] !== undefined) { done(_previews[key]); return }
        if (!live || !app || !app.workspace) { done(""); return }
        app.workspace.screenshotPreview(path, maxEdge, (url) => {
            if (maxEdge <= 640 && url !== "") {
                const keys = Object.keys(_previews)
                if (keys.length >= 60) delete _previews[keys[0]]
                _previews[key] = url
            }
            done(url)
        })
    }

    // ---- actions ------------------------------------------------------------------------------
    // paths: files for the message (see uploadAttachment); the agent gets them after the text.
    function send(agentId, text, paths) {
        paths = paths || []
        if (!live) return Mock.send(agentId, (text + paths.map(p => "\n[attached: " + p + "]").join("")).trim())
        const a = agent(agentId)
        if (!a || (text.trim() === "" && paths.length === 0)) return
        if (paths.length > 0) a.sendWithAttachments(text, paths)
        else a.send(text)
    }
    // A file picked on the phone (file:// or content:// URL): its bytes go to the computer, which stores
    // them. Returns the path there ("" if it couldn't be read or saved). Demo mode has no computer.
    function uploadAttachment(url) {
        if (!live) return Attach.localPath(url) || url
        const bytes = Attach.readFile(url)
        return bytes.byteLength > 0 && app ? app.saveAttachment(Attach.fileName(url), bytes) : ""
    }
    // Files of the agent's project matching `query` (relative paths), for @ mentions.
    function mentionFiles(agentId, query) {
        const a = live ? agent(agentId) : null
        return a ? a.mentionFiles(query, 6) : []
    }
    function markRead(agentId) {
        if (!live) return Mock.markRead(agentId)
        const a = agent(agentId)
        if (a && a.unreadCount > 0) a.markRead()
    }
    function interrupt(agentId) {
        if (!live) return Mock.setAgent(agentId, { status: "idle", statusText: "Interrupted" })
        const a = agent(agentId)
        if (a) a.interrupt()
    }
    function stopAgent(agentId) {
        if (!live) return Mock.stopAgent(agentId)
        const a = agent(agentId)
        if (a) a.stop()
    }
    function resumeAgent(agentId) {
        if (!live) return Mock.resumeAgent(agentId)
        const a = agent(agentId)
        if (a) a.resume()
    }
    function resumeAll() {
        if (!live) return Mock.resumeAll()
        if (app) app.resumeAll()
    }
    function setMode(agentId, mode) {
        if (!live) return Mock.setAgent(agentId, { permissionMode: mode })
        const a = agent(agentId)
        if (a) a.permissionMode = mode
    }
    function setModel(agentId, model) {
        if (!live) return Mock.setAgent(agentId, { model: model })
        const a = agent(agentId)
        if (a) a.setModel(model)
    }
    function setEffort(agentId, effort) {
        if (!live) return Mock.setAgent(agentId, { effort: effort })
        const a = agent(agentId)
        if (a) a.setEffort(effort)
    }
    // opts: {engine, role, model, effort, permissionMode, projectPath, prompt, worktree}. Returns the agent.
    function createAgent(opts) {
        if (!live) return Mock.createAgent(opts)
        if (!app) return null
        return app.createAgent({ engine: opts.engine, role: opts.role, model: opts.model, effort: opts.effort,
                                 permissionMode: opts.permissionMode, cwd: opts.projectPath, prompt: opts.prompt,
                                 isolation: opts.worktree ? "worktree" : "" })
    }
    // A message from you to an agent, on the team channel (Comms).
    function messageAgent(name, text) {
        const a = agentByName(name)
        if (!live) {
            Mock.comms.push({ id: "c" + (Mock.comms.length + 1), from: "you", to: name, kind: "message", text: text, when: new Date(), open: false })
            if (a) Mock.send(a.id, text)
            Mock.touch()
            return
        }
        if (a && app) app.sendDirect(a.id, text)
    }
    function setProject(path) {
        project = path
        rev++
    }

    // The "Ask Orchestrator" help agent: started on the server the first time. Returns it, or null.
    function openHelper() {
        if (!live) return null
        if (!app) return null
        for (let i = 0; i < app.agents.count; ++i) {
            const a = app.agents.at(i)
            if (a && a.role === "helper") return a
        }
        return app.openHelper()
    }

    // Terminal sessions on the computer. mode: takeover | whenIdle | fork (live) or resume (recent).
    // Returns the new agent, or null (the scanner's error signal says why).
    function refreshSessions() {
        if (live && app) app.scanner.refresh()
    }
    function grabSession(session, mode) {
        if (!live || !app || session.demo) return null
        return app.scanner.grab(session, mode)
    }
    // the agent already running a saved session, if any
    function agentForSession(sessionId) {
        for (const a of agents) if (a.sessionId === sessionId) return a
        return null
    }

    // Answer an inbox item. It goes away at once; on the server it's done a moment later, when the
    // Undo in the snackbar has gone (or the app goes to the background), or once we're connected
    // again. Returns the undo function.
    function resolve(itemId, action, payload) {
        if (!live) return Mock.resolve(itemId, action, payload)
        const it = attention.find(i => i.id === itemId)
        if (!it) return null
        const p = { item: it, action: action, payload: payload, at: Date.now() + 4500 }
        _pending.push(p)
        _hidden[it.id] = true
        if (it.requestId) _optimistic[it.requestId] = _stateAfter(it.type, action)
        _pendingTimer.start()
        rebuild()
        return function undo() {
            const i = _pending.indexOf(p)
            if (i < 0) return
            _pending.splice(i, 1)
            delete _hidden[it.id]
            if (it.requestId) delete _optimistic[it.requestId]
            rebuild()
            s.rev++
        }
    }
    function commitAll() {
        if (!Link.connected) return
        const due = _pending
        _pending = []
        for (const p of due) _commit(p.item, p.action, p.payload)
    }

    // proposed workers (spawn cards): tick / untick, model and effort
    function toggleWorker(w) {
        w.accepted = !w.accepted
        if (live) {
            if (w.accepted) delete _unticked[w.proposalId]
            else _unticked[w.proposalId] = true
        }
    }
    function setWorkerModel(w, model) {
        w.model = model
        if (live && app) app.spawnQueue.setChoice(w.proposalId, w.engine, model)
    }
    function setWorkerEffort(w, effort) {
        w.effort = effort
        if (live && app) app.spawnQueue.setEffort(w.proposalId, effort)
    }

    // backlogs
    function approveProposed(b) {
        if (!live) { b.total += b.proposed; b.proposed = 0; Mock.touch(); return }
        if (app) app.backlogs.approveAll(b.id)
    }
    function stopBacklog(b) {
        if (!live) { b.status = "paused"; b.running = 0; Mock.touch(); return }
        if (app) app.backlogs.stop(b.id)
    }
    function pauseBacklog(b) {
        if (!live) { b.status = "paused"; Mock.touch(); return }
        if (app) app.backlogs.pause(b.id)
    }
    function startBacklog(b) {
        if (!live) { b.status = "running"; Mock.touch(); return }
        if (app) app.backlogs.start(b.id)
    }

    // ---- internals ----------------------------------------------------------------------------
    property var _hidden: ({})             // inbox item id -> answered here, not committed yet
    property var _optimistic: ({})         // requestId -> state shown until the server's arrives
    property var _pending: []              // [{item, action, payload, at}]
    property var _unticked: ({})           // proposalId -> left out of "Accept"
    property var _seenAt: ({})             // inbox item id -> when this phone first saw it
    property string _sigAgents: ""
    property string _sigAttention: ""
    property string _sigComms: ""
    property string _sigProjects: ""
    property string _sigGoals: ""
    property string _sigBacklogs: ""
    property string _sigResume: ""
    property string _sigWorkflows: ""
    property string _sigExperts: ""
    property string _sigProducts: ""
    property string _sigLiveSessions: ""
    property string _sigRecentSessions: ""

    property Timer _pendingTimer: Timer {
        interval: 250
        repeat: true
        onTriggered: {
            if (!Link.connected) return // kept until we're back
            const now = Date.now()
            const due = s._pending.filter(p => p.at <= now)
            s._pending = s._pending.filter(p => p.at > now)
            for (const p of due) s._commit(p.item, p.action, p.payload)
            if (s._pending.length === 0) stop()
        }
    }
    // leaving the app: send what's been answered (Android may stop us any time after this)
    property Connections _lifecycle: Connections {
        target: Qt.application
        function onStateChanged() { if (Qt.application.state !== Qt.ApplicationActive) s.commitAll() }
    }

    function _stateAfter(type, action) {
        if (type === "plan") return action === "approve" ? "allowed" : "denied"
        return action === "deny" || action === "reject" || action === "never" || action === "decline" ? "denied" : "allowed"
    }

    function _commit(it, action, payload) {
        if (!app) return
        const a = agent(it.agentId)
        switch (it.type) {
        case "permission":
            if (a) a.respondPermission(it.requestId, action === "deny" ? "deny" : action === "always" ? "allowAlways" : "allow",
                                       action === "deny" ? (payload || "") : "")
            break
        case "plan":
            if (a) a.respondPermission(it.requestId, action === "approve" ? "allow" : "deny",
                                       action === "approve" ? "" : (payload || "Keep planning; don't make changes yet."))
            break
        case "ask":
            if (!a) break
            if (action === "answer") a.answerToolQuestion(it.requestId, payload)
            else a.respondPermission(it.requestId, "deny", "")
            break
        case "approval":
            if (action === "never" && it.category) app.approvals.setPolicy(it.category, "deny")
            if (a) a.respondPermission(it.requestId, action === "approve" ? "allow" : "deny", "")
            break
        case "question":
            app.answerQuestion(it.commsId, payload || "")
            break
        case "spawn":
            if (action === "decline") {
                app.spawnQueue.rejectAll(it.agentId)
            } else {
                for (const w of it.workers) {
                    if (w.accepted) app.spawnQueue.accept(w.proposalId)
                    else app.spawnQueue.reject(w.proposalId, "Not needed")
                }
            }
            break
        }
    }

    function shortPath(p) { return (p || "").replace(/^\/(home|Users)\/[^\/]+/, "~") }
    readonly property var _palette: ["#7c7ff7", "#3ccfbf", "#f2b544", "#e879c6", "#5fb3f9", "#ee8b62", "#8bd16b", "#a48bfa"]
    function _colorFor(path) {
        let h = 0
        for (let i = 0; i < path.length; ++i) h = (h * 31 + path.charCodeAt(i)) | 0
        return _palette[Math.abs(h) % _palette.length]
    }
    function _when(id, t) {
        if (t && !isNaN(new Date(t).getTime())) return new Date(t)
        if (!_seenAt[id]) _seenAt[id] = new Date()
        return _seenAt[id]
    }
    // tool input -> a +/- text the cards show as a diff
    function _diffOf(toolName, d) {
        const lines = (t, mark) => String(t).split("\n").slice(0, 40).map(l => mark + l).join("\n")
        if (d.old_string !== undefined || d.new_string !== undefined)
            return [lines(d.old_string || "", "-"), lines(d.new_string || "", "+")].filter(x => x !== "-" && x !== "+").join("\n")
        if (Array.isArray(d.edits))
            return d.edits.slice(0, 4).map(e => lines(e.old_string || "", "-") + "\n" + lines(e.new_string || "", "+")).join("\n")
        if (toolName === "Write" && d.content !== undefined) return lines(d.content, "+")
        if (d.before !== undefined || d.after !== undefined)
            return [lines(d.before || "", "-"), lines(d.after || "", "+")].filter(x => x !== "-" && x !== "+").join("\n")
        return ""
    }
    function _replace(name, sigName, value, sig) {
        if (s[sigName] === sig) return false
        s[sigName] = sig
        s[name] = value
        return true
    }

    // Rebuild the lists from the server's state (coalesced: called after every change it reports).
    function rebuild() {
        if (!live) { _fromMock(); return }
        if (!app) return
        let changed = false

        // agents (the helper lives in the desktop's "Ask Orchestrator", not in a project)
        const list = []
        for (let i = 0; i < app.agents.count; ++i) {
            const a = app.agents.at(i)
            if (a && a.role !== "helper") list.push(a)
        }
        changed |= _replace("agents", "_sigAgents", list,
                            list.map(a => [a.id, a.parentId, a.projectPath, a.name, a.status, a.pendingPermissions].join("|")).join("\n"))

        // inbox
        const items = []
        for (const a of list) {
            for (const p of (a.pendingPermissionList || [])) {
                const d = p.toolDetail || {}
                const type = p.toolKind === "approval" ? "approval" : p.toolName === "ExitPlanMode" ? "plan"
                           : p.toolName === "AskUserQuestion" ? "ask" : "permission"
                const id = a.id + ":" + p.requestId
                items.push({ id: id, type: type, agentId: a.id, requestId: p.requestId, when: _when(id),
                             tool: p.toolName, toolKind: p.toolKind, summary: p.toolSummary || "", description: p.text || "",
                             diff: _diffOf(p.toolName, d), text: type === "plan" ? String(d.plan || p.toolSummary || "") : (p.text || ""),
                             questions: d.questions || [], category: d.category || "", title: p.toolSummary || "",
                             categoryLabel: d.categoryLabel || d.category || "Change" })
            }
        }
        const batches = {}
        for (let i = 0; i < app.spawnQueue.count; ++i) {
            const r = app.spawnQueue.get(i)
            if (r.state !== "pending") continue
            const id = "spawn:" + r.orchestratorId
            if (!batches[id]) {
                batches[id] = { id: id, type: "spawn", agentId: r.orchestratorId, when: _when(id, r.createdAt), workers: [] }
                items.push(batches[id])
            }
            batches[id].workers.push({ proposalId: r.proposalId, name: r.name, tier: r.tier || "", engine: r.engine, model: r.model,
                                       effort: r.effort || "", mode: r.permissionMode || "", worktree: r.isolation === "worktree",
                                       task: r.task, reason: r.reason || "", accepted: !_unticked[r.proposalId] })
        }
        const msgs = []
        for (let i = 0; i < app.comms.count; ++i) {
            const m = app.comms.get(i)
            const you = n => n === "user" ? "you" : n
            const open = m.kind === "question" && m.state === "pending"
            msgs.push({ id: m.msgId, from: you(m.fromName), to: you(m.toName), fromId: m.fromId, toId: m.toId,
                         kind: m.kind, text: m.text, when: _when("c:" + m.msgId, m.timestamp), open: open })
            if (open) {
                const id = "q:" + m.msgId
                items.push({ id: id, type: "question", agentId: m.fromId, commsId: m.msgId, fromName: you(m.fromName),
                             toName: you(m.toName), text: m.text, suggestions: [], when: _when(id, m.timestamp) })
            }
        }
        const shown = items.filter(i => !_hidden[i.id])
        shown.sort((x, y) => x.when - y.when)
        changed |= _replace("attention", "_sigAttention", shown,
                            shown.map(i => i.id + (i.type === "spawn" ? i.workers.map(w => w.proposalId + w.model + w.effort).join(",") : "")).join("|"))
        changed |= _replace("comms", "_sigComms", msgs, msgs.map(c => c.id + (c.open ? "?" : "")).join("|"))
        // answered and gone on the server: forget them
        const present = {}
        for (const i of items) present[i.id] = true
        for (const id in _hidden) if (!present[id] && !_pending.some(p => p.item.id === id)) delete _hidden[id]
        for (const rid in _optimistic) if (!items.some(i => i.requestId === rid) && !_pending.some(p => p.item.requestId === rid)) delete _optimistic[rid]

        // projects: the desktop's (pinned first), then any other an agent runs in
        const projs = []
        const seen = {}
        const add = (path, name, branch) => {
            if (!path || seen[path]) return
            seen[path] = true
            const n = name || path.replace(/\/+$/, "").replace(/^.*\//, "") || path
            projs.push({ path: path, name: n, letter: n.charAt(0).toUpperCase(), color: _colorFor(path), branch: branch || "",
                         display: shortPath(path) })
        }
        const ws = app.workspace ? app.workspace.projects : []
        for (const p of ws) if (p.pinned) add(p.path, p.name, p.branch)
        for (const p of ws) if (!p.pinned && p.agentCount > 0) add(p.path, p.name, p.branch)
        for (const a of list) add(pathOf(a), "", "")
        changed |= _replace("projects", "_sigProjects", projs, projs.map(p => p.path + "|" + p.name + "|" + p.branch).join("\n"))

        // goals, backlogs
        const g = (app.goals ? app.goals.goals : []).map(x => ({
            id: x.id, title: x.objective, agentId: x.agentId, projectPath: x.projectPath, status: x.status,
            parallel: !!x.parallel, turns: x.turns || 0,
            todos: (x.todos || []).map(t => ({ text: t.text, status: t.status, block: t.block || 0 }))
        }))
        changed |= _replace("goals", "_sigGoals", g, JSON.stringify(g))
        const b = (app.backlogs ? app.backlogs.backlogs : []).map(x => {
            const c = x.counts || {}
            const open = (c.todo || 0) + (c.running || 0)
            return { id: x.id, name: x.name, expert: x.expertName || "", projectPath: x.projectPath,
                     status: x.running ? "running" : open === 0 && (x.total || 0) > 0 ? "done" : "paused",
                     total: x.total || 0, done: c.done || 0, running: c.running || 0, proposed: c.proposed || 0, failed: c.failed || 0 }
        })
        changed |= _replace("backlogs", "_sigBacklogs", b, JSON.stringify(b))

        const ls = app.lastSession || {}
        const names = (ls.count || 0) > 0 && !ls.dismissed ? (ls.names || []) : []
        changed |= _replace("resumableNames", "_sigResume", names, names.join("|"))

        // library (read only on the phone) and the session scanner
        const wf = app.workspace ? app.workspace.workflows : []
        changed |= _replace("workflows", "_sigWorkflows", wf, JSON.stringify(wf))
        const ex = app.workspace ? app.workspace.experts : []
        changed |= _replace("experts", "_sigExperts", ex, JSON.stringify(ex))
        const pr = app.workspace ? app.workspace.products : []
        changed |= _replace("products", "_sigProducts", pr, JSON.stringify(pr))
        const sc = app.scanner
        const live_ = sc ? sc.liveSessions : []
        const recent = sc ? sc.recentSessions : []
        changed |= _replace("liveSessions", "_sigLiveSessions", live_, JSON.stringify(live_))
        changed |= _replace("recentSessions", "_sigRecentSessions", recent, JSON.stringify(recent))

        if (changed) rev++
    }

    function _fromMock() {
        for (const i of Mock.attention) if (!i.when) i.when = Mock.ago(i.mins || 0)
        for (const c of Mock.comms) if (!c.when) c.when = Mock.ago(c.mins || 0)
        agents = Mock.agents
        attention = Mock.attention
        comms = Mock.comms
        projects = Mock.projects
        goals = Mock.goals
        backlogs = Mock.backlogs
        resumableNames = Mock.resumable.map(id => Mock.agent(id)).filter(a => a && inProject(a)).map(a => a.name)
        workflows = Mock.workflows
        experts = Mock.experts
        products = Mock.products
        liveSessions = Mock.liveSessions
        recentSessions = Mock.recentSessions
        rev++
    }

    // ---- change feeds -------------------------------------------------------------------------
    function _changed() { Qt.callLater(s.rebuild) }
    property Connections _mockWatch: Connections {
        target: s.live ? null : Mock
        function onRevChanged() { s._fromMock() }
    }
    property Connections _agentsWatch: Connections {
        target: s.app ? s.app.agents : null
        function onCountChanged() { s._changed() }
        function onDataChanged() { s._changed() }
        function onModelReset() { s._changed() }
    }
    property Connections _commsWatch: Connections {
        target: s.app ? s.app.comms : null
        function onCountChanged() { s._changed() }
        function onDataChanged() { s._changed() }
        function onModelReset() { s._changed() }
    }
    property Connections _spawnWatch: Connections {
        target: s.app ? s.app.spawnQueue : null
        function onCountChanged() { s._changed() }
        function onDataChanged() { s._changed() }
        function onModelReset() { s._changed() }
    }
    property Connections _workspaceWatch: Connections {
        target: s.app ? s.app.workspace : null
        function onProjectsChanged() { s._changed() }
        function onWorkflowsChanged() { s._changed() }
        function onExpertsChanged() { s._changed() }
        function onProductsChanged() { s._changed() }
    }
    property Connections _scannerWatch: Connections {
        target: s.app ? s.app.scanner : null
        function onChanged() { s._changed() }
        function onError(message) { Nav.snack(message || "Couldn't open that session") }
    }
    property Connections _goalsWatch: Connections {
        target: s.app ? s.app.goals : null
        function onGoalsChanged() { s._changed() }
    }
    property Connections _backlogsWatch: Connections {
        target: s.app ? s.app.backlogs : null
        function onBacklogsChanged() { s._changed() }
    }
    property Connections _appWatch: Connections {
        target: s.app
        function onLastSessionChanged() { s._changed() }
        function onCountsChanged() { s._changed() }
    }
    onLiveChanged: {
        _sigAgents = _sigAttention = _sigComms = _sigProjects = _sigGoals = _sigBacklogs = _sigResume = ""
        _sigWorkflows = _sigExperts = _sigProducts = _sigLiveSessions = _sigRecentSessions = ""
        project = ""
        rebuild()
    }
    onAppChanged: rebuild()
    Component.onCompleted: rebuild()
}
