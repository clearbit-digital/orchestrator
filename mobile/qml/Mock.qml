pragma Singleton
import QtQuick

// Sample data for demo mode (Store.qml shows it instead of a server's). Agent objects use the desktop
// Agent's property names (id, name, title, engine, role, status, statusText, model, effort,
// permissionMode, parentId, projectPath, costUsd, contextTokens, contextWindow, unreadCount,
// pendingPermissions, lastActivity, …) and transcript items have the TranscriptModel's roles, so
// the screens show both the same way. The actions only change this sample data.
QtObject {
    id: m

    property int rev: 0                    // bumped on every change (Store follows it)
    property string defaultProject: "~/projects/acme-web"   // where new sample agents go
    property int itemSeq: 0

    signal itemAppended(string agentId, var item)
    signal itemChanged(string agentId, string requestId, string state)

    readonly property var projects: [
        { path: "~/projects/acme-web", name: "acme-web", letter: "A", color: "#7c7ff7", branch: "main" },
        { path: "~/projects/docs", name: "docs", letter: "D", color: "#3ccfbf", branch: "main" },
        { path: "~/projects/citybuilder", name: "citybuilder", letter: "C", color: "#f2b544", branch: "dev" },
        { path: "~/projects/legacy-api", name: "legacy-api", letter: "L", color: "#e879c6", branch: "master" }
    ]

    readonly property var usage: ({
        status: "ok", message: "On track — about 20% of the weekly quota left at the reset.",
        fiveHour: { used: 0.42, projected: 0.71, resets: "15:22" },
        sevenDay: { used: 0.31, projected: 0.78, resets: "Wed 13:07" },
        cmd: { plan: "Pro", used: 0.38, requests: 412, renewsIn: 9 },
        spendToday: 2.99, tokensToday: 1040000
    })

    property var agents: []
    property var attention: []
    property var comms: []
    property var transcripts: ({})
    property var goals: []
    property var backlogs: []
    property var resumable: ["a11"]
    property var workflows: [
        { id: "plan-build-review", name: "Plan, build, review", builtin: true,
          description: "One orchestrator plans, workers build in parallel, a reviewer checks the result.",
          body: "1. The orchestrator writes a short plan.\n2. Workers take one task each, in their own worktrees.\n3. A reviewer reads every diff before it is merged." },
        { id: "release-checklist", name: "Release checklist", builtin: false,
          description: "Bump the version, run the tests, tag and write the notes.",
          body: "- Bump the version\n- Run the full test suite\n- Tag the commit\n- Write the release notes" }
    ]
    property var experts: [
        { id: "qml-reviewer", name: "QML reviewer", skills: ["review-qml", "check-bindings"],
          description: "Reviews QML for binding loops and layout mistakes." },
        { id: "docs-writer", name: "Docs writer", skills: [],
          description: "Keeps the README and changelog in step with the code." }
    ]
    property var products: [
        { id: "orchestrator", name: "Orchestrator", description: "Desktop app, server and the phone app.",
          subprojects: [{ name: "desktop", path: "/home/dan/projects/orchestrator", platform: "linux" },
                        { name: "mobile", path: "/home/dan/projects/orchestrator/mobile", platform: "android" }] }
    ]
    property var approvals: [
        { id: "screenshots", label: "Screen capture", description: "Agents may grab the screen to look at the app they are building.", policy: "ask", defaultPolicy: "ask" },
        { id: "experts", label: "Expert changes", description: "Agents may edit an expert's preprompt or skills.", policy: "ask", defaultPolicy: "ask" },
        { id: "backlog", label: "Backlog items", description: "Agents may propose work items for a backlog.", policy: "allow", defaultPolicy: "ask" }
    ]
    // Screenshots agents saved on the computer (no image data in demo mode: tiles show a placeholder)
    property var screenshots: [
        { path: "/demo/inbox.png", fileName: "inbox.png", caption: "Inbox with two pending permissions", agentName: "frontend",
          projectPath: "/home/dan/projects/orchestrator", createdAt: ago(25), demo: true },
        { path: "/demo/settings.png", fileName: "settings.png", caption: "Settings dialog, Phone tab", agentName: "backend",
          projectPath: "/home/dan/projects/orchestrator", createdAt: ago(60 * 5), demo: true },
        { path: "/demo/landing.png", fileName: "landing.png", caption: "", agentName: "web",
          projectPath: "/home/dan/projects/website", createdAt: ago(60 * 30), demo: true }
    ]
    property var liveSessions: [
        { engine: "claude", pid: 4182, sessionId: "demo-live-1", cwd: "/home/dan/projects/orchestrator", title: "Fix the flaky reconnect test",
          status: "busy", terminal: "kitty", demo: true }
    ]
    property var recentSessions: [
        { engine: "claude", sessionId: "demo-recent-1", cwd: "/home/dan/projects/orchestrator", title: "Wire up the Android app",
          updatedAt: ago(95), sizeBytes: 2400000, demo: true },
        { engine: "cmd", sessionId: "demo-recent-2", cwd: "/home/dan/projects/website", title: "Tidy the landing page copy",
          updatedAt: ago(60 * 26), sizeBytes: 380000, demo: true }
    ]

    function agent(id) {
        for (const a of agents) if (a.id === id) return a
        return null
    }
    function transcript(agentId) { return transcripts[agentId] || [] }

    // ---- actions (sample data only) -------------------------------------------------------
    function touch() { rev++ }

    function setAgent(id, props) {
        const a = agent(id)
        if (!a) return
        for (const k in props) a[k] = props[k]
        touch()
    }

    // Answer an inbox item. Returns an undo function.
    function resolve(itemId, action, payload) {
        const idx = attention.findIndex(i => i.id === itemId)
        if (idx < 0) return null
        const item = attention[idx]
        const a = agent(item.agentId)
        const before = { status: a.status, statusText: a.statusText, pendingPermissions: a.pendingPermissions }
        attention.splice(idx, 1)

        const stillPending = attention.some(i => i.agentId === a.id)
        let state = action
        switch (item.type) {
        case "permission":
            a.pendingPermissions = Math.max(0, a.pendingPermissions - 1)
            state = action === "deny" ? "denied" : "allowed"
            break
        case "plan": state = action === "approve" ? "allowed" : "denied"; a.permissionMode = action === "approve" ? "acceptEdits" : a.permissionMode; break
        case "question":
            for (const c of comms) if (c.id === item.commsId) c.open = false
            if (payload) comms.push({ id: "c" + (comms.length + 1), from: "you", to: item.fromName, kind: "reply", text: payload, when: new Date(), open: false })
            break
        }
        if (!stillPending && a.status === "waiting") {
            a.status = "busy"
            a.statusText = action === "deny" || action === "reject" || action === "decline" ? "Continuing without it" : "Working"
        }
        if (item.requestId) setRequestState(a.id, item.requestId, state)
        touch()

        return function undo() {
            attention.splice(Math.min(idx, attention.length), 0, item)
            for (const k in before) a[k] = before[k]
            if (item.type === "question") for (const c of comms) if (c.id === item.commsId) c.open = true
            if (item.requestId) setRequestState(a.id, item.requestId, "pending")
            touch()
        }
    }

    // Inline permission / plan items in the transcript follow their inbox item.
    function setRequestState(agentId, requestId, state) {
        for (const it of transcript(agentId)) if (it.requestId === requestId) it.permissionState = state
        itemChanged(agentId, requestId, state)
    }

    function send(agentId, text) {
        const a = agent(agentId)
        if (!a || text.trim() === "") return
        const injected = a.status === "busy"
        append(agentId, { kind: "user", text: text, meta: injected ? { note: "injected mid-turn" } : {} })
        if (!injected) {
            a.status = "busy"
            a.statusText = "Thinking…"
            append(agentId, { kind: "assistant", text: "", streaming: true })
        }
        a.unreadCount = 0
        touch()
        replyTimer.agentId = agentId
        replyTimer.restart()
    }

    function append(agentId, item) {
        const list = transcripts[agentId] || (transcripts[agentId] = [])
        const it = norm(item)
        list.push(it)
        itemAppended(agentId, it)
    }

    function markRead(agentId) {
        const a = agent(agentId)
        if (a && a.unreadCount > 0) { a.unreadCount = 0; touch() }
    }

    function stopAgent(id) { setAgent(id, { status: "stopped", statusText: "Stopped" }) }
    function resumeAgent(id) {
        setAgent(id, { status: "busy", statusText: "Resuming its saved session" })
        resumable = resumable.filter(r => r !== id)
    }
    function resumeAll() { for (const id of resumable.slice()) resumeAgent(id) }

    function createAgent(opts) {
        const n = agents.length + 1
        const a = mkAgent({
            id: "a" + (100 + n), name: opts.name || (opts.role === "orchestrator" ? "orchestrator-" + n : "agent-" + n), engine: opts.engine, role: opts.role,
            model: opts.model, effort: opts.effort, permissionMode: opts.permissionMode,
            projectPath: opts.projectPath, status: "busy", statusText: "Starting",
            title: opts.prompt ? (opts.prompt.length > 60 ? opts.prompt.slice(0, 57).trim() + "…" : opts.prompt) : "New session",
            worktreeBranch: opts.worktree ? "orch/agent-" + n : ""
        })
        agents.push(a)
        transcripts[a.id] = [norm({ kind: "system", text: "Session started · " + Theme.engineName(a.engine) + " · " + a.model })]
        if (opts.prompt) send(a.id, opts.prompt)
        touch()
        return a
    }

    property Timer replyTimer: Timer {
        property string agentId
        interval: 1400
        onTriggered: {
            const a = m.agent(agentId)
            const list = m.transcripts[agentId] || []
            for (let i = list.length - 1; i >= 0; --i) {
                if (list[i].kind === "assistant" && list[i].streaming) {
                    list[i].streaming = false
                    list[i].text = "This is a UI preview — no agent is connected yet, so your message wasn't sent anywhere."
                    m.itemChanged(agentId, "stream", "done")
                    break
                }
            }
            if (a && a.statusText === "Thinking…") { a.status = "idle"; a.statusText = "Idle" }
            m.touch()
        }
    }

    // ---- sample data ----------------------------------------------------------------------
    function ago(mins) { return new Date(Date.now() - mins * 60000) }

    function mkAgent(o) {
        return {
            id: o.id, name: o.name, title: o.title || "", engine: o.engine || "claude", role: o.role || "standalone",
            status: o.status || "idle", statusText: o.statusText || Theme.statusLabel(o.status || "idle"),
            model: o.model || "sonnet", effort: o.effort || "medium", permissionMode: o.permissionMode || "default",
            parentId: o.parentId || "", projectPath: o.projectPath || defaultProject, cwd: o.projectPath || defaultProject,
            costUsd: o.costUsd || 0, contextTokens: o.contextTokens || 0, contextWindow: o.contextWindow || 200000,
            inputTokens: o.inputTokens || 0, outputTokens: o.outputTokens || 0, turnCount: o.turnCount || 0,
            unreadCount: o.unreadCount || 0, pendingPermissions: o.pendingPermissions || 0,
            worktreeBranch: o.worktreeBranch || "", summary: o.summary || "", task: o.task || "",
            lastActivity: ago(o.mins || 0), sessionId: "5f0c1e2a-" + o.id
        }
    }

    // Every transcript item carries every role (ListModel fixes its roles on first use), shaped like
    // the TranscriptModel's: a plan is a permission request for ExitPlanMode, a bus message's kind is
    // in meta.msgKind.
    function norm(i) {
        const plan = i.kind === "plan"
        const meta = Object.assign({}, i.meta || {})
        if (i.kind === "bus") meta.msgKind = i.msgKind || "message"
        return {
            itemId: "m" + (++itemSeq), kind: plan ? "permission" : i.kind, text: plan ? "" : (i.text || ""),
            toolName: plan ? "ExitPlanMode" : (i.toolName || ""), toolKind: i.toolKind || "",
            toolSummary: i.toolSummary || "", toolOutput: i.toolOutput || "", toolStatus: i.toolStatus || "done",
            toolDetail: plan ? { plan: i.text || "" } : (i.toolDetail || {}),
            fromName: i.fromName || "", toName: i.toName || "", direction: i.direction || "",
            requestId: i.requestId || "", permissionState: i.permissionState || "", streaming: !!i.streaming,
            meta: meta, timestamp: i.timestamp || ago(i.mins || 0)
        }
    }
    function tool(name, kind, summary, output, status) {
        return { kind: "tool", toolName: name, toolKind: kind, toolSummary: summary, toolOutput: output || "", toolStatus: status || "done" }
    }
    function bus(from, to, text, msgKind) { return { kind: "bus", fromName: from, toName: to, text: text, msgKind: msgKind || "message" } }

    Component.onCompleted: {
        const acme = "~/projects/acme-web", docs = "~/projects/docs", city = "~/projects/citybuilder", legacy = "~/projects/legacy-api"
        agents = [
            mkAgent({ id: "a1", name: "orchestrator", role: "orchestrator", model: "opus", effort: "high", permissionMode: "acceptEdits",
                      status: "busy", statusText: "Waiting for agents", title: "OAuth Migration with Tests", projectPath: acme,
                      costUsd: 1.84, contextTokens: 61000, inputTokens: 412000, outputTokens: 9800, turnCount: 3,
                      summary: "Coordinating backend + frontend on the OAuth migration; contract pinned in shared/auth.ts",
                      task: "Migrate the auth flow to OAuth and add tests" }),
            mkAgent({ id: "a2", name: "backend", role: "worker", parentId: "a1", model: "sonnet", status: "waiting",
                      statusText: "Waiting for permission · Bash", title: "OAuth Callback and Token Rotation", projectPath: acme,
                      costUsd: 0.62, contextTokens: 34000, inputTokens: 188000, outputTokens: 4200, pendingPermissions: 1, unreadCount: 1,
                      worktreeBranch: "orch/backend-oauth", turnCount: 2,
                      summary: "Callback route done; rotating refresh tokens on every use. Wants to run the auth tests." }),
            mkAgent({ id: "a3", name: "frontend", engine: "cmd", role: "worker", parentId: "a1", model: "deepseek/deepseek-v4-pro",
                      effort: "high", permissionMode: "accept-edits", status: "busy", statusText: "Writing web/src/auth/useSession.ts",
                      title: "PKCE Login Screen", projectPath: acme, costUsd: 0.09, contextTokens: 41000, contextWindow: 128000,
                      inputTokens: 240000, outputTokens: 6100, worktreeBranch: "orch/frontend-pkce", turnCount: 4,
                      summary: "Login screen with GitHub/Google buttons done; wiring silent refresh" }),
            mkAgent({ id: "a4", name: "billing", model: "sonnet", permissionMode: "plan", status: "waiting", statusText: "Waiting for plan approval",
                      title: "Stripe Usage-Based Billing", projectPath: acme, costUsd: 0.21, contextTokens: 22000, mins: 6, pendingPermissions: 1,
                      inputTokens: 64000, outputTokens: 2900 }),
            mkAgent({ id: "a5", name: "docs-site", engine: "cmd", model: "moonshotai/kimi-k3", status: "idle", title: "Fix API Reference Anchors",
                      projectPath: docs, costUsd: 0.03, contextTokens: 22000, contextWindow: 256000, mins: 14, unreadCount: 1,
                      summary: "Fixed all three anchors; link lint passes" }),
            mkAgent({ id: "a6", name: "search-lead", role: "goal", model: "sonnet", status: "waiting", statusText: "Asked you a question",
                      title: "Docs Full-Text Search", projectPath: docs, costUsd: 0.48, contextTokens: 52000, mins: 2 }),
            mkAgent({ id: "a7", name: "search-box", engine: "cmd", role: "goal-worker", parentId: "a6", model: "deepseek/deepseek-v4-pro",
                      status: "busy", statusText: "Adding the / shortcut", title: "Search Box with Shortcut", projectPath: docs, costUsd: 0.04 }),
            mkAgent({ id: "a8", name: "results-page", engine: "cmd", role: "goal-worker", parentId: "a6", model: "deepseek/deepseek-v4-pro",
                      status: "busy", statusText: "Highlighting snippets", title: "Results Page with Snippets", projectPath: docs, costUsd: 0.05 }),
            mkAgent({ id: "a9", name: "Texture Enhancer · brick wall", engine: "cmd", model: "deepseek/deepseek-v4-pro", status: "waiting",
                      statusText: "Waiting for approval · Update expert", title: "Brick Wall Texture Upscale", projectPath: city,
                      costUsd: 0.12, mins: 9, pendingPermissions: 1 }),
            mkAgent({ id: "a10", name: "map-goal", role: "goal", model: "opus", effort: "high", permissionMode: "default", status: "waiting",
                      statusText: "Waiting for permission · Edit", title: "Realistic Map Layout", projectPath: city, costUsd: 0.93,
                      contextTokens: 88000, mins: 1, pendingPermissions: 1 }),
            mkAgent({ id: "a11", name: "legacy-api", model: "sonnet", status: "stopped", statusText: "Stopped mid-task — resume to continue",
                      title: "Remove v1 Endpoints", projectPath: legacy, costUsd: 0.37, contextTokens: 47000, mins: 640 })
        ]

        attention = [
            { id: "p1", type: "permission", agentId: "a2", requestId: "perm-1", tool: "Bash", toolKind: "bash",
              summary: "npm run test -- server/auth", description: "Run the auth test suite", mins: 1 },
            { id: "sp1", type: "spawn", agentId: "a1", mins: 2, workers: [
                { name: "e2e-tests", tier: "medium", engine: "claude", model: "sonnet", effort: "medium", mode: "acceptEdits", worktree: true, accepted: true,
                  task: "Write Playwright end-to-end tests for the GitHub and Google OAuth login flows (happy path, denied consent, expired refresh token).",
                  reason: "Multi-step test design across two providers — medium tier is enough." },
                { name: "docs", tier: "ok", engine: "cmd", model: "deepseek/deepseek-v4-pro", effort: "high", mode: "accept-edits", worktree: false, accepted: true,
                  task: "Update docs/auth.md for the new OAuth flow: setup of the GitHub/Google apps, env vars, token lifetimes.",
                  reason: "Well-specified writing task — OK tier." },
                { name: "security-review", tier: "great", engine: "claude", model: "opus", effort: "high", mode: "plan", worktree: false, accepted: true,
                  task: "Review the token rotation and PKCE implementation for security issues (replay, CSRF on the callback, token leakage in logs).",
                  reason: "Security review needs careful reasoning — great tier." }
            ] },
            { id: "q1", type: "question", agentId: "a3", commsId: "c6", fromName: "frontend", toName: "backend", mins: 0,
              text: "What's the exact callback path — /auth/github/callback or /api/auth/callback?provider=github?",
              suggestions: ["/auth/github/callback", "/api/auth/callback?provider=github"] },
            { id: "pl1", type: "plan", agentId: "a4", requestId: "plan-1", mins: 6,
              text: "**Usage-based billing**\n\n1. Add a `usage_events` table and a nightly aggregation job\n2. Report usage to Stripe metered prices (`usage_records`)\n3. Show current-period usage on the Billing page\n4. Ship behind the `billing.metered` flag, off by default\n\nTouches `server/billing/*`, `web/src/pages/Billing.tsx` and one migration." },
            { id: "q2", type: "question", agentId: "a6", commsId: "c7", fromName: "search-lead", toName: "you", mins: 2,
              text: "Should the search index include the changelog pages? They're 40% of all pages but rarely searched.",
              suggestions: ["Include them", "Leave them out", "Only the last year"] },
            { id: "p2", type: "permission", agentId: "a10", requestId: "perm-2", tool: "Edit", toolKind: "edit",
              summary: "src/gen/districts.ts", description: "Vary block sizes by district", mins: 1,
              diff: "-const BLOCK = 80;\n+const BLOCK = { downtown: 60, residential: 90, industrial: 140 };\n   export function layout(district) {\n-  return grid(BLOCK);\n+  return grid(BLOCK[district.kind]);" },
            { id: "ap1", type: "approval", agentId: "a9", category: "Update an expert", mins: 9,
              title: "Update expert “Texture Enhancer”",
              text: "Tileable textures need the seam offset step — without it every upscale showed visible seams.",
              diff: "   1. Upscale with Real-ESRGAN (x2).\n+  2. For tileable textures, offset by 50% and blend the seams (16 px) before and after upscaling.\n-  2. Regenerate normal/roughness maps.\n+  3. Regenerate normal/roughness maps." }
        ]

        comms = [
            { id: "c1", from: "orchestrator", to: "backend", kind: "task", mins: 12, open: false,
              text: "Implement /auth/:provider/callback and refresh-token rotation against shared/auth.ts" },
            { id: "c2", from: "orchestrator", to: "frontend", kind: "task", mins: 12, open: false,
              text: "Build the OAuth login screen with PKCE redirect; store SessionToken" },
            { id: "c3", from: "backend", to: "orchestrator", kind: "question", mins: 7, open: false,
              text: "Should refresh tokens be rotated on every use, or only when < 5 min from expiry?" },
            { id: "c4", from: "orchestrator", to: "backend", kind: "reply", mins: 7, open: false,
              text: "Rotate on every use and revoke the old one — reuse detection matters more than the extra write." },
            { id: "c5", from: "frontend", to: "orchestrator", kind: "message", mins: 3, open: false,
              text: "Login screen done. Using `expiresAt` to schedule silent refresh 60s early. Waiting on the callback URL format." },
            { id: "c6", from: "frontend", to: "backend", kind: "question", mins: 0, open: true,
              text: "What's the exact callback path — /auth/github/callback or /api/auth/callback?provider=github?" },
            { id: "c7", from: "search-lead", to: "you", kind: "question", mins: 2, open: true,
              text: "Should the search index include the changelog pages? They're 40% of all pages but rarely searched." },
            { id: "c8", from: "search-lead", to: "search-box", kind: "task", mins: 5, open: false,
              text: "Add a search box to the header with a / keyboard shortcut; results come from /api/search." }
        ]

        const t = {}
        t.a1 = [
            { kind: "system", text: "Session started · Claude Code 2.1.288 · opus · ~/projects/acme-web", mins: 14 },
            { kind: "user", mins: 14, text: "Migrate the login flow from session cookies to OAuth (GitHub + Google). Split the work: one agent on the backend, one on the frontend, and have them coordinate on the token contract. Add tests." },
            { kind: "thinking", mins: 14, text: "Two independent surfaces — `server/auth` and `web/src/auth`. The shared contract is the `/api/session` response shape; I'll pin that first so both workers build against the same thing." },
            { kind: "assistant", mins: 13, text: "I'll pin down the token contract first, then split the work.\n\n**Plan**\n1. Define `SessionToken` in `shared/auth.ts`\n2. `backend` → OAuth callback routes + refresh rotation (Claude Code)\n3. `frontend` → login screen, PKCE redirect, token storage (Command Code)\n4. I'll review both and run the e2e suite." },
            tool("Read", "read", "server/auth/session.ts", "export async function createSession(user: User) {\n  const sid = randomBytes(32).toString('hex');\n  await redis.set(`sess:${sid}`, user.id, 'EX', 86400);\n  return sid;\n}"),
            tool("Write", "write", "shared/auth.ts", "export interface SessionToken {\n  accessToken: string;\n  refreshToken: string;\n  expiresAt: number;\n  provider: 'github' | 'google';\n}"),
            tool("spawn_agent", "orchestrate", "backend · Claude Code · OAuth callback routes", "Spawned agent a2 (backend)"),
            tool("spawn_agent", "orchestrate", "frontend · Command Code · login screen + PKCE", "Spawned agent a3 (frontend)"),
            bus("backend", "orchestrator", "Should refresh tokens be rotated on every use, or only when < 5 min from expiry?", "question"),
            bus("orchestrator", "backend", "Rotate on every use and revoke the old one — reuse detection matters more than the extra write.", "reply"),
            bus("frontend", "orchestrator", "Login screen done. Using `expiresAt` to schedule silent refresh 60s early. Waiting on the callback URL format."),
            tool("wait_for_agents", "orchestrate", "backend, frontend", "", "running")
        ]
        t.a2 = [
            bus("orchestrator", "backend", "Implement /auth/:provider/callback and refresh-token rotation against shared/auth.ts", "task"),
            { kind: "assistant", text: "Starting with the callback handler. I'll reuse the existing `redis` client for refresh-token storage." },
            tool("Bash", "bash", "rg -n \"createSession\" server/", "server/auth/session.ts:3:export async function createSession(user: User) {\nserver/routes/login.ts:18:  const sid = await createSession(user);\nserver/routes/signup.ts:41:  const sid = await createSession(user);"),
            tool("Edit", "edit", "server/routes/login.ts", "-  const sid = await createSession(user);\n-  res.cookie('sid', sid, { httpOnly: true });\n+  const token = await issueToken(user, provider);\n+  res.json(token satisfies SessionToken);"),
            bus("backend", "orchestrator", "Should refresh tokens be rotated on every use, or only when < 5 min from expiry?", "question"),
            bus("orchestrator", "backend", "Rotate on every use and revoke the old one — reuse detection matters more than the extra write.", "reply"),
            { kind: "permission", requestId: "perm-1", permissionState: "pending", toolName: "Bash", toolKind: "bash",
              toolSummary: "npm run test -- server/auth", text: "Run the auth test suite" }
        ]
        t.a3 = [
            bus("orchestrator", "frontend", "Build the OAuth login screen with PKCE redirect; store SessionToken", "task"),
            tool("read_file", "read", "web/src/auth/Login.tsx", "Read 1/1 file, 84 lines"),
            tool("edit_file", "edit", "web/src/auth/Login.tsx", "-<form onSubmit={submitPassword}>\n+<ProviderButtons onSelect={startPkce} />"),
            bus("frontend", "orchestrator", "Login screen done. Using `expiresAt` to schedule silent refresh 60s early. Waiting on the callback URL format."),
            { kind: "assistant", text: "Now wiring the silent-refresh timer into `useSession()`", streaming: true }
        ]
        t.a4 = [
            { kind: "user", mins: 8, text: "Add usage-based billing with Stripe metered prices. Plan it first, don't change anything yet." },
            tool("Read", "read", "server/billing/plans.ts", "export const PLANS = { free: {...}, pro: { price: 'price_pro_monthly' } }"),
            tool("Grep", "search", "subscription_items", "server/billing/stripe.ts:44  const items = sub.items.data;\nserver/billing/webhooks.ts:12  case 'customer.subscription.updated':"),
            { kind: "plan", requestId: "plan-1", permissionState: "pending", mins: 6,
              text: "**Usage-based billing**\n\n1. Add a `usage_events` table and a nightly aggregation job\n2. Report usage to Stripe metered prices (`usage_records`)\n3. Show current-period usage on the Billing page\n4. Ship behind the `billing.metered` flag, off by default" }
        ]
        t.a5 = [
            { kind: "user", mins: 20, text: "Fix the broken anchors in the API reference sidebar." },
            tool("shell_command", "bash", "npm run lint:links", "✖ 3 broken anchors\n  api/clients.md#retries\n  api/clients.md#timeouts\n  guides/auth.md#oauth", "error"),
            { kind: "assistant", mins: 14, text: "Fixed all three anchors — the headings were renamed in `a41c2e` but the sidebar wasn't regenerated. `npm run lint:links` now passes." },
            { kind: "result", mins: 14, text: "Done in 48s · $0.03 · 61k in · 1.9k out" }
        ]
        t.a6 = [
            { kind: "system", text: "Goal · Add full-text search to the docs site", mins: 30 },
            { kind: "assistant", mins: 28, text: "Block 1 is done: the index builds at docs build time (214 pages, 380 KB gzipped) and `/api/search` returns ranked snippets.\n\nStarting block 2 with two workers in parallel." },
            tool("spawn_agents", "orchestrate", "search-box, results-page", "Spawned 2 goal workers"),
            bus("search-lead", "you", "Should the search index include the changelog pages? They're 40% of all pages but rarely searched.", "question")
        ]
        t.a9 = [
            { kind: "assistant", mins: 10, text: "Upscaled `brick_wall_albedo.png` 2× and regenerated the normal map; seams fixed with a 16 px offset blend." },
            { kind: "system", mins: 9, text: "Proposed an update to the expert “Texture Enhancer” — waiting for your approval" }
        ]
        t.a10 = [
            { kind: "assistant", mins: 3, text: "Districts are in. Next: vary block sizes per district so downtown is dense and industrial blocks are large." },
            { kind: "permission", requestId: "perm-2", permissionState: "pending", toolName: "Edit", toolKind: "edit",
              toolSummary: "src/gen/districts.ts", text: "Vary block sizes by district" }
        ]
        t.a11 = [
            { kind: "user", mins: 700, text: "Remove the v1 endpoints that have had no traffic for 90 days." },
            tool("Bash", "bash", "node scripts/traffic.js --since 90d --version v1", "14 endpoints, 9 with zero requests"),
            { kind: "assistant", mins: 650, text: "9 endpoints have no traffic. Removing them one router at a time and running the contract tests after each." },
            { kind: "system", mins: 640, text: "Stopped when the app quit — resume to continue in the same session" }
        ]
        for (const id in t) t[id] = t[id].map(norm)
        transcripts = t

        goals = [
            { id: "g1", title: "Add full-text search to the docs site", agentId: "a6", projectPath: docs, status: "active", parallel: true, turns: 14,
              todos: [
                { text: "Build the search index at docs build time", status: "done", block: 1 },
                { text: "Expose /api/search with ranking + snippets", status: "done", block: 1 },
                { text: "Search box with keyboard shortcut (/)", status: "in_progress", block: 2 },
                { text: "Results page with highlighted snippets", status: "in_progress", block: 2 },
                { text: "Index rebuild in CI", status: "pending", block: 2 },
                { text: "End-to-end test: search → result → page", status: "pending", block: 3 } ] },
            { id: "g2", title: "Realistic map layout", agentId: "a10", projectPath: city, status: "active", parallel: false, turns: 22,
              todos: [
                { text: "Survey the current generator and its parameters", status: "done" },
                { text: "Add a curved arterial road network", status: "done" },
                { text: "Introduce districts (downtown, residential, industrial)", status: "done" },
                { text: "Vary block sizes by district", status: "in_progress" },
                { text: "Place parks and plazas", status: "pending" },
                { text: "Keep the spawn point reachable", status: "pending" },
                { text: "Screenshot before/after and compare", status: "pending" } ] }
        ]

        backlogs = [
            { id: "b1", name: "3D props", expert: "Blender prop modeller", projectPath: city, status: "running", total: 12, done: 5, running: 2, proposed: 3, failed: 0 },
            { id: "b2", name: "Bug triage", expert: "Bug fixer", projectPath: acme, status: "paused", total: 6, done: 1, running: 0, proposed: 0, failed: 1 },
            { id: "b3", name: "Docs polish", expert: "Tech writer", projectPath: docs, status: "done", total: 8, done: 8, running: 0, proposed: 0, failed: 0 }
        ]
        touch()
    }
}
