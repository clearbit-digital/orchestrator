# Integrating Experts, Backlogs, Screenshots, Products and Goals

These pages and dialogs live in `qml/experts/`, `qml/backlogs/`, `qml/gallery/`, `qml/products/` and
`qml/goals/`. They are self-contained: each one reads `App` directly, shows toasts with `Store.toast`,
and reports navigation through **signals**. Wire them into the shell the same way as `WorkflowsPage`:
put the page in the content stack in `Main.qml`, add a `Store.view` value, a sidebar `NavItem` and
a command-palette action.

`qml/gallery/Gallery_Pages.qml` is a standalone preview harness, not part of the app. It only seeds
sample data when its data dir is a scratch dir.

## 1. Store helpers (qml/Store.qml)

```qml
// views: … | experts | backlogs | screenshots | products | goals
function openExperts()     { view = "experts" }
function openBacklogs()    { view = "backlogs" }
function openScreenshots() { view = "screenshots" }
function openProducts()    { view = "products" }
function openGoals()       { view = "goals" }
```

## 2. Pages in the content stack (qml/Main.qml, next to `WorkflowsPage`)

```qml
ExpertsPage {
    id: expertsPage
    anchors.fill: parent
    visible: Store.view === "experts"
    onAgentStarted: (a) => Store.openAgent(a)       // expert builder / "Run…" agent
}
BacklogsPage {
    id: backlogsPage
    anchors.fill: parent
    visible: Store.view === "backlogs"
    onAgentStarted: (a) => Store.openAgent(a)       // AI planner from "Propose items"
    onOpenAgentRequested: (id) => Store.openAgentId(id)
    onOpenExpertRequested: (id) => { Store.openExperts(); if (id !== "") expertsPage.select(id) }
    onCreateExpertRequested: { Store.openExperts(); expertsPage.openBuilder("") }   // or expertsPage.newExpert()
}
ScreenshotsPage {
    id: screenshotsPage
    anchors.fill: parent
    visible: Store.view === "screenshots"
    onOpenAgentRequested: (id) => Store.openAgentId(id)
}
ProductsPage {
    id: productsPage
    anchors.fill: parent
    visible: Store.view === "products"
}
GoalsPage {
    id: goalsPage
    anchors.fill: parent
    visible: Store.view === "goals"
    onOpenAgentRequested: (id) => Store.openAgentId(id)
    onGoalStarted: (goalId, agent) => { if (agent) Store.openAgent(agent) }
}
```

Every page also has `showClose` and `closeRequested()`. Use them if a page is shown as an overlay.

## 3. Sidebar nav entries (qml/sidebar/Sidebar.qml, after "Workflows")

```qml
NavItem {
    Layout.fillWidth: true
    iconName: "target"; text: "Goals"
    active: Store.view === "goals"
    badge: App.goals.goals.filter(g => g.status === "paused").length   // goals waiting for you
    onClicked: Store.openGoals()
}
NavItem {
    Layout.fillWidth: true
    iconName: "list-todo"; text: "Backlogs"
    active: Store.view === "backlogs"
    badge: App.backlogs.backlogs.filter(b => b.running).length
    badgeTint: Theme.busy
    onClicked: Store.openBacklogs()
}
NavItem { Layout.fillWidth: true; iconName: "graduation-cap"; text: "Experts";     active: Store.view === "experts";     onClicked: Store.openExperts() }
NavItem { Layout.fillWidth: true; iconName: "images";         text: "Screenshots"; active: Store.view === "screenshots"; onClicked: Store.openScreenshots() }
NavItem { Layout.fillWidth: true; iconName: "blocks";         text: "Products";    active: Store.view === "products";    onClicked: Store.openProducts() }
```

## 4. Command palette (qml/dialogs/CommandPalette.qml + `runAction` in Main.qml)

```qml
// CommandPalette — actions list
out.push(act("New goal…", "newGoal", "target", "", "One agent pursues an objective over many turns"))
out.push(act("Goals", "goals", "target", ""))
out.push(act("Backlogs", "backlogs", "list-todo", "", "Queues of work done by experts"))
out.push(act("New backlog…", "newBacklog", "plus"))
out.push(act("Experts", "experts", "graduation-cap", "", "Agent presets: preprompt, skills"))
out.push(act("Build an expert with AI…", "buildExpert", "sparkles"))
out.push(act("Screenshots", "screenshots", "images"))
out.push(act("Ask an agent for screenshots…", "askScreenshots", "camera"))
out.push(act("Products", "products", "blocks", "", "Subprojects and smart dispatch"))
if (cur && Object.keys(App.workspace.productFor(cur.cwd)).length > 0)
    out.push(act("Dispatch " + cur.name + "'s change to siblings…", "dispatch", "split"))

// Main.qml — runAction(action)
case "goals": Store.openGoals(); break
case "newGoal": Store.openGoals(); goalsPage.newGoal(a ? a.projectPath : ""); break
case "backlogs": Store.openBacklogs(); break
case "newBacklog": Store.openBacklogs(); backlogsPage.newBacklog(a ? a.projectPath : ""); break
case "experts": Store.openExperts(); break
case "buildExpert": Store.openExperts(); expertsPage.openBuilder(""); break
case "screenshots": Store.openScreenshots(); break
case "askScreenshots": Store.openScreenshots(); screenshotsPage.askForScreenshots(a ? a.id : ""); break
case "products": Store.openProducts(); break
case "dispatch": if (a) dispatchDialog.openFor(a); break      // DispatchDialog { id: dispatchDialog } in Main
```

## 5. Agent view mounts

**Dispatch chip (agent header).** In `qml/agent/AgentHeader.qml`, add it to the chip row after the
permission-mode chip. It hides itself unless `App.workspace.productFor(agent.cwd)` is non-empty, and
it owns its `DispatchDialog`:

```qml
DispatchChip { agent: h.agent }
```

To add a "Dispatch change to siblings…" entry to `AgentContextMenu`, put a `DispatchDialog { id: dd }`
in the window and call `dd.openFor(agent)`.

**Goal panel.** For agents that pursue a goal, use the inspector or the area above the transcript.

```qml
// qml/inspector/Inspector.qml — above the Team/Details stack (or as its own "Goal" tab)
GoalPanel {
    readonly property string gid: insp.agent ? (App.goals.goals.length, App.goals.goalForAgent(insp.agent.id)) : ""
    Layout.fillWidth: true
    Layout.margins: 12
    goalId: gid
    visible: gid !== ""
    maxListHeight: 280
}
// or in qml/agent/AgentView.qml, above SpawnConfirmPanel:
//   GoalPanel { x: tx.columnX; width: tx.columnWidth; goalId: …; showObjective: false }
```

`GoalPanel` properties: `goalId`, `showObjective` (true), `showAgent` (false; keep it false inside that
agent's own view), `framed` (true = card), `maxListHeight` (320). Signal: `openAgentRequested(agentId)`.

**Screenshots of an agent.** Agent context menu: "Ask for screenshots…" → `Store.openScreenshots();
screenshotsPage.askForScreenshots(agent.id)`.

## 6. Public API reference

| Component | Properties | Signals / functions |
|---|---|---|
| `ExpertsPage` | `selectedId`, `aiOpen`, `tab` (prompt/skills), `showClose` | `agentStarted(agent)`, `closeRequested()`; `select(id)`, `newExpert()`, `openBuilder(goal)`, `refineWithAi()`, `save()` |
| `ExpertBuilderPanel` | `refineId`, `refineName`, `refine`, `engine`, `model`, `project` | `agentStarted(agent)`, `closeRequested()`; `prefill(goal)` |
| `ModelChoice` | `engine`, `model` (input), `value` (read), `showTier`, `placeholder` | `edited(model)` |
| `BacklogsPage` | `selectedId`, `all`, `view` (alias), `showClose` | `agentStarted`, `openAgentRequested(id)`, `openExpertRequested(id)`, `createExpertRequested()`, `closeRequested()`; `select(id)`, `newBacklog(projectPath)`, `editBacklog(id)` |
| `BacklogView` | `backlogId`, `filter` | `agentStarted`, `openAgentRequested`, `openExpertRequested`, `editRequested`; `openPropose()` |
| `BacklogDialog` | – | `created(id)`, `saved(id)`, `deleted(id)`, `createExpertRequested()`; `openNew(projectPath)`, `openEdit(id)` |
| `ProposeItemsDialog` | – | `agentStarted(agent)`; `openFor(backlogId)` |
| `ScreenshotsPage` | `project`, `agentKey`, `density`, `showClose` | `openAgentRequested(id)`, `closeRequested()`; `selectProject(path)`, `askForScreenshots(agentId)`, `openLightbox(i)`, `reload()` |
| `ScreenshotLightbox` | `shots`, `index` | `openAgentRequested(id)`, `deleteRequested(shot)`; `openAt(i)` |
| `RequestScreenshotsDialog` | – | `requested(agentId)`; `openFor(projectPath, agentId)` |
| `ProductsPage` | `showClose` | `closeRequested()`; `newProduct()`, `editProduct(id)` |
| `ProductEditor` | – | `saved(id)`, `deleted(id)`; `openNew()`, `openEdit(id)` |
| `DispatchDialog` | – | `dispatched(targets)`; `openFor(agent)` |
| `DispatchChip` | `agent` | `openDispatch()` |
| `GoalsPage` | `selectedId`, `all`, `showClose` | `openAgentRequested(id)`, `goalStarted(goalId, agent)`, `closeRequested()`; `newGoal(cwd, objective)`, `select(id)` |
| `NewGoalDialog` | – | `goalStarted(goalId, agent)`; `openFor(cwd, objective)` |
| `GoalPanel` | `goalId`, `showObjective`, `showAgent`, `framed`, `maxListHeight` | `openAgentRequested(id)` |

Calls that start agents: `startExpertBuilder`, `createAgent` (NewAgentDialog), `proposeItems`,
`start` / `runItem` / `retryItem` (backlogs), `requestScreenshots` (wakes a stopped agent),
`dispatchChange` (queues proposals only) and `startGoal` / `goals.resume`.
