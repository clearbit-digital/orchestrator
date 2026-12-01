pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Standalone harness for the qml/features components (not used by the app).
// Load it as the root object (initial properties: scene, startZoom, gitRepo) with --demo
// data; scenes: components | menu | context | workflows | workflows-edit | overview |
// overview-form | overview-git | spawn | spawn-menu | settings | worktree-confirm.
ApplicationWindow {
    id: win
    property string scene: "components"
    property real startZoom: 1
    property string gitRepo: ""             // a git checkout for IsolationToggle / overview-git
    width: 1440
    height: 900
    visible: true
    color: Theme.bg
    title: "Feature gallery — " + scene
    font.family: Theme.fontSans
    font.pixelSize: 13

    readonly property string home: App.homePath()
    readonly property string acme: home + "/projects/acme-web"
    function agentNamed(n) {
        for (let i = 0; i < App.agents.count; ++i)
            if (App.agents.at(i).name === n) return App.agents.at(i)
        return null
    }
    function orch() {
        for (let i = 0; i < App.agents.count; ++i)
            if (App.agents.at(i).role === "orchestrator") return App.agents.at(i)
        return null
    }
    readonly property var sampleProjects: [
        { path: acme, name: "acme-web", isGit: true, branch: "main", agentCount: 4, busyCount: 2, waitingCount: 1, hasContext: true, pinned: true },
        { path: home + "/projects/docs", name: "docs", isGit: true, branch: "feat/oauth-docs-refresh", agentCount: 1, busyCount: 0, waitingCount: 0, hasContext: false, pinned: false },
        { path: home + "/orchestrator", name: "orchestrator", isGit: false, branch: "", agentCount: 0, busyCount: 0, waitingCount: 0, hasContext: false, pinned: true }
    ]

    QtObject {
        id: mockAgent
        property string id: "cc-mock"
        property string name: "backend"
        property string engine: "claude"
        property bool alive: true
        property string worktreeBranch: "orch/backend-3f9a2"
        property string worktreePath: win.home + "/.local/share/Orchestrator/worktrees/acme-web/backend-3f9a2"
        property var btwHistory: [
            { id: "b1", question: "Why rotate refresh tokens instead of sliding sessions?", state: "done", timestamp: new Date(Date.now() - 9 * 60000),
              answer: "Rotation lets us detect **token reuse**: every refresh issues a new token and revokes the old one, so a stolen token that gets replayed trips `RefreshReuseError` and we revoke the whole family.\n\nSliding sessions can't tell a thief from the user." },
            { id: "b2", question: "Which file holds the cookie settings?", state: "done", timestamp: new Date(Date.now() - 4 * 60000),
              answer: "`server/auth/session.ts` — `cookieOptions()` sets `httpOnly`, `sameSite: \"lax\"` and the 30-day `maxAge`." },
            { id: "b3", question: "Are you planning to touch the login routes?", state: "pending", timestamp: new Date(), answer: "" }
        ]
        function btw(q) {
            btwHistory = btwHistory.concat([{ id: "b" + (btwHistory.length + 1), question: q, state: "pending", timestamp: new Date(), answer: "" }])
        }
        function clearBtw() { btwHistory = [] }
        function stop() { alive = false }
    }
    QtObject {
        id: mockErrAgent
        property string name: "docs"
        property var btwHistory: [
            { id: "e1", question: "What did you change in docs/auth.md?", state: "error", timestamp: new Date(),
              answer: "There is no conversation to ask about yet." }
        ]
        function btw(q) {}
        function clearBtw() { btwHistory = [] }
    }

    Component.onCompleted: {
        Store.demo = true
        if (startZoom > 0) Store.uiScale = startZoom
        Qt.callLater(setup)
    }
    function setup() {
        switch (scene) {
        case "menu":
            menuHeader.openMenu(null)
            Qt.callLater(() => {
                const m = menuHeader.menu
                m.popup(menuHeader, 120, menuHeader.height)
                Qt.callLater(() => {
                    // open "Improvement search" ▸ "Claude Code"
                    for (let i = 0; i < m.count; ++i) {
                        const it = m.itemAt(i)
                        if (it && it.subMenu && it.text === "Improvement search") {
                            m.currentIndex = i
                            it.clicked()
                            const sub = it.subMenu
                            Qt.callLater(() => {
                                for (let j = 0; j < sub.count; ++j) {
                                    const s2 = sub.itemAt(j)
                                    if (s2 && s2.subMenu && s2.text === "Claude Code") { sub.currentIndex = j; s2.clicked() }
                                }
                            })
                        }
                    }
                })
            })
            break
        case "context":
            App.workspace.setProjectContext(acme, "## Conventions\n- TypeScript strict mode; no `any` in new code\n- API handlers live in `server/routes`, one file per resource\n- Use `pnpm`, never `npm`\n\n## Commands\n- Build: `pnpm build`\n- Test: `pnpm test -- --run`\n\n## Don'ts\n- Don't touch `legacy/` — it's frozen until the migration lands\n- Never commit `.env*` files\n")
            ctxDialog.openFor(acme)
            Qt.callLater(() => ctxDialog.mode = "split")
            break
        case "workflows-edit":
            workflowsPage.select("builtin-worktrees")
            workflowsPage.editorMode = "split"
            break
        case "overview-form":
            overview.formOpen = true
            break
        case "spawn-menu":
            Qt.callLater(() => spawnPanel.openChangeAll())
            break
        case "worktree-confirm":
            wtChip.requestRemove()
            break
        case "workflows-saved": {
            const id = App.workspace.saveWorkflow({ name: "Acme feature flow", description: "Worktrees per worker, independent review, merge after e2e passes.",
                body: "## Where to work\n- Every worker gets `isolation: \"worktree\"`.\n\n## Verification\n- `pnpm test -- --run` and `pnpm e2e` must pass.\n" })
            workflowsPage.select(id)
            workflowsPage.aiOpen = false
            break
        }
        case "overview-merge":
            Qt.callLater(() => { overview.merge({ branch: "orch/conflict-77aa" }) })
            break
        case "selftest":
            selfTest()
            break
        }
    }

    // ---- scenes -----------------------------------------------------------------------
    Loader {
        anchors.fill: parent
        sourceComponent: {
            switch (win.scene) {
            case "components": case "menu": return componentsScene
            case "workflows": case "workflows-edit": case "workflows-saved": return workflowsScene
            case "overview": case "overview-form": case "overview-git": case "overview-merge": return overviewScene
            case "selftest": return selftestScene
            case "spawn": case "spawn-menu": return spawnScene
            case "settings": return settingsScene
            default: return componentsScene
            }
        }
    }

    ProjectContextDialog { id: ctxDialog }
    property ProjectGroupHeader menuHeader: null
    property WorkflowsPage workflowsPage: null
    property ProjectOverview overview: null
    property SpawnConfirmPanel spawnPanel: null
    property WorktreeChip wtChip: null

    // sidebar mock with project groups
    component SidebarMock: Rectangle {
        color: Theme.bgSidebar
        ColumnLayout {
            anchors.fill: parent
            spacing: 0
            SectionHeader {
                Layout.fillWidth: true
                Layout.leftMargin: 18
                Layout.rightMargin: 10
                Layout.topMargin: 16
                Layout.bottomMargin: 2
                text: "Projects"
                detail: "3"
            }
            Repeater {
                model: win.sampleProjects
                delegate: ColumnLayout {
                    id: grp
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    Layout.topMargin: index > 0 ? 6 : 0
                    spacing: 0
                    ProjectGroupHeader {
                        id: hdr
                        Layout.fillWidth: true
                        project: grp.modelData
                        collapseKey: ""
                        expanded: grp.index < 2
                        Component.onCompleted: if (grp.index === 0) win.menuHeader = hdr
                    }
                    Repeater {
                        model: grp.index === 0 ? ["orchestrator", "backend", "frontend"] : grp.index === 1 ? ["docs"] : []
                        delegate: AgentRow {
                            required property string modelData
                            Layout.fillWidth: true
                            agent: win.agentNamed(modelData)
                            depth: modelData === "orchestrator" ? 0 : 1
                            projectPath: "gallery"
                            visible: agent !== null
                        }
                    }
                }
            }
            Item { Layout.fillHeight: true }
        }
    }

    component Card: Rectangle {
        id: card
        default property alias content: cardCol.data
        property string title
        radius: Theme.r5
        color: Theme.surface
        border.color: Theme.border
        implicitHeight: cardCol.implicitHeight + 40
        ColumnLayout {
            id: cardCol
            x: 18
            y: 16
            width: parent.width - 36
            spacing: 14
            SectionHeader { Layout.fillWidth: true; text: card.title }
        }
    }

    Component {
        id: componentsScene
        RowLayout {
            spacing: 0
            SidebarMock { Layout.fillHeight: true; Layout.preferredWidth: Theme.sidebarWidth }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
            Flickable {
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentHeight: mid.implicitHeight + 48
                clip: true
                ColumnLayout {
                    id: mid
                    x: 24
                    y: 24
                    width: parent.width - 48
                    spacing: 16
                    Card {
                        Layout.fillWidth: true
                        title: "New agent dialog additions"
                        FormRow {
                            label: "Workflow"
                            hint: "optional"
                            WorkflowPicker { workflowId: "builtin-worktrees" }
                        }
                        IsolationToggle { cwd: win.gitRepo; agentName: "backend"; checked: true }
                        IsolationToggle { cwd: "/tmp" }
                        WorkerPolicyEditor { compact: true }
                    }
                    Card {
                        Layout.fillWidth: true
                        title: "Allowed workers (expanded)"
                        WorkerPolicyEditor {
                            policy: ({ claude: [], cmd: ["stealth/space-bunny-alpha", "zai-org/glm-5.3"] })
                        }
                    }
                    Card {
                        Layout.fillWidth: true
                        title: "Chips & badges"
                        RowLayout {
                            spacing: 10
                            WorktreeChip { id: chip1; agent: mockAgent; Component.onCompleted: win.wtChip = chip1 }
                            Repeater {
                                model: ["god", "great", "medium", "ok", "bad", ""]
                                delegate: TierBadge { required property string modelData; tier: modelData }
                            }
                            TierPicker { tier: "great" }
                        }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
            ColumnLayout {
                Layout.fillHeight: true
                Layout.fillWidth: false
                Layout.preferredWidth: Theme.inspectorWidth
                spacing: 0
                BtwPanel {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredHeight: 3
                    agent: mockAgent
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
                BtwPanel {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredHeight: 1
                    showHeader: false
                    agent: mockErrAgent
                }
            }
        }
    }

    Component {
        id: workflowsScene
        RowLayout {
            spacing: 0
            SidebarMock { Layout.fillHeight: true; Layout.preferredWidth: Theme.sidebarWidth }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
            WorkflowsPage {
                id: wp
                Layout.fillWidth: true
                Layout.fillHeight: true
                Component.onCompleted: win.workflowsPage = wp
            }
        }
    }

    Component {
        id: overviewScene
        RowLayout {
            spacing: 0
            SidebarMock { Layout.fillHeight: true; Layout.preferredWidth: Theme.sidebarWidth }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
            ProjectOverview {
                id: po
                Layout.fillWidth: true
                Layout.fillHeight: true
                projectPath: win.scene === "overview-git" || win.scene === "overview-merge" ? win.gitRepo : win.acme
                autoRefresh: win.scene === "overview-git" || win.scene === "overview-merge"
                Component.onCompleted: {
                    win.overview = po
                    if (po.autoRefresh) return
                    const be = win.agentNamed("backend"), fe = win.agentNamed("frontend")
                    po.branches = [
                        { branch: "orch/backend-3f9a2", ahead: 4, behind: 1, merged: false, lastCommit: new Date(Date.now() - 12 * 60000),
                          subject: "Rotate refresh tokens on every use", worktreePath: win.home + "/.local/share/Orchestrator/worktrees/acme-web/backend-3f9a2",
                          agentId: be ? be.id : "", agentName: "backend" },
                        { branch: "orch/frontend-a71c0", ahead: 2, behind: 0, merged: false, lastCommit: new Date(Date.now() - 31 * 60000),
                          subject: "Login screen with PKCE redirect", worktreePath: "", agentId: fe ? fe.id : "", agentName: "frontend" },
                        { branch: "orch/e2e-tests-9b3d1", ahead: 0, behind: 3, merged: true, lastCommit: new Date(Date.now() - 26 * 3600000),
                          subject: "Playwright tests for the GitHub login flow", worktreePath: "", agentId: "", agentName: "" }
                    ]
                    po.lastRefresh = new Date()
                    po.mergeErrorBranch = "orch/frontend-a71c0"
                }
            }
        }
    }

    Component {
        id: spawnScene
        RowLayout {
            spacing: 0
            SidebarMock { Layout.fillHeight: true; Layout.preferredWidth: Theme.sidebarWidth }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true
                // agent-view mock: transcript area + panel above a composer
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 0
                    spacing: 0
                    Item { Layout.fillWidth: true; Layout.fillHeight: true
                        Text {
                            anchors.centerIn: parent
                            text: "(transcript)"
                            color: Theme.textDisabled
                        }
                    }
                    SpawnConfirmPanel {
                        id: sp
                        Layout.fillWidth: true
                        Layout.maximumWidth: Theme.contentMax
                        Layout.alignment: Qt.AlignHCenter
                        Layout.leftMargin: 24
                        Layout.rightMargin: 24
                        Layout.bottomMargin: 10
                        orchestratorId: win.orch() ? win.orch().id : ""
                        Component.onCompleted: win.spawnPanel = sp
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.maximumWidth: Theme.contentMax
                        Layout.alignment: Qt.AlignHCenter
                        Layout.leftMargin: 24
                        Layout.rightMargin: 24
                        Layout.bottomMargin: 20
                        implicitHeight: 84
                        radius: Theme.r5
                        color: Theme.surfaceRaised
                        border.color: Theme.border
                        Text { x: 14; y: 12; text: "Message orchestrator…"; color: Theme.textFaint }
                    }
                }
            }
            Rectangle { Layout.fillHeight: true; Layout.preferredWidth: 1; color: Theme.border }
            // mission-control style: whole queue in a narrower column
            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: 420
                color: Theme.bg
                ColumnLayout {
                    x: 16
                    y: 20
                    width: parent.width - 32
                    spacing: 10
                    SectionHeader { Layout.fillWidth: true; text: "Needs your attention" }
                    SpawnConfirmPanel { Layout.fillWidth: true; orchestratorId: "" }
                }
            }
        }
    }

    Component {
        id: settingsScene
        Rectangle {
            color: Theme.bg
            RowLayout {
                anchors.fill: parent
                anchors.margins: 24
                spacing: 24
                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentHeight: favCol.implicitHeight
                    clip: true
                    ColumnLayout {
                        id: favCol
                        width: parent.width
                        SectionHeader { Layout.fillWidth: true; text: "Favourite models" }
                        FavouriteModelsEditor { Layout.fillWidth: true }
                    }
                }
                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentHeight: tierCol.implicitHeight
                    clip: true
                    ColumnLayout {
                        id: tierCol
                        width: parent.width
                        SectionHeader { Layout.fillWidth: true; text: "Model tiers" }
                        ModelTiersEditor { Layout.fillWidth: true }
                    }
                }
            }
        }
    }

    // ---- logic checks (scene "selftest"): prints PASS/FAIL lines and quits ----------------
    property WorkerPolicyEditor policyUnderTest: null
    Component {
        id: selftestScene
        Item {
            WorkerPolicyEditor { id: pt; Component.onCompleted: win.policyUnderTest = pt }
        }
    }
    function check(name, got, want) {
        const g = JSON.stringify(got), w = JSON.stringify(want)
        console.warn((g === w ? "PASS " : "FAIL ") + name + (g === w ? "" : "  got " + g + " want " + w))
    }
    function selfTest() {
        Qt.callLater(() => {
            const p = policyUnderTest
            check("policy: starts unrestricted", p.policy, {})
            check("summary: unrestricted", p.summary, "Any harness, any model")
            p.setEngine("cmd", false)
            check("policy: cmd off", p.policy, { claude: [] })
            p.setModels("claude", ["opus", "sonnet"])
            check("policy: claude subset", p.policy, { claude: ["opus", "sonnet"] })
            check("summary: subset", p.summary, "Claude Code · opus, sonnet")
            p.setEngine("cmd", true)
            p.setModels("cmd", ["stealth/space-bunny-alpha"])
            check("summary: both", p.summary, "Claude Code · opus, sonnet; Command Code · space-bunny-alpha only")
            p.setModels("claude", [])
            p.setModels("cmd", [])
            check("policy: normalises back to {}", p.policy, {})
            p.setConfirm(false)
            check("confirmSpawns off", p.confirmSpawns, false)
            const wf = App.workspace.saveWorkflow({ name: "Selftest flow", description: "d", body: "b" })
            check("workflow saved", App.workspace.workflow(wf).name, "Selftest flow")
            App.workspace.deleteWorkflow(wf)
            check("workflow deleted", App.workspace.workflow(wf).name === undefined, true)
            Qt.quit()
        })
    }

    ToastHost {
        id: toasts
        z: 100
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: 16
    }
    Connections {
        target: Store
        function onToast(title, body, agentId, level) { toasts.push(title, body, agentId, level) }
    }
}
