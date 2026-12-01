# qml/features — integration guide

Everything here lives in the `Orchestrator` module (picked up by the `qml/**/*.qml`
glob). It uses only `Theme`, `Icons`, `Fmt`, `Store`, `Ui`, `App` and the stock
controls. Nothing in the shell has been changed. This file lists, for each component,
where to mount it and which signals the shell has to handle.

New icons in `assets/icons/`: `git-branch`, `pin`, `pin-off`, `book-open`, `scan-search`,
`columns-2`, `copy-plus`, `save`, `message-circle-question`, `arrow-left`.

`FeatureGallery.qml` is a standalone harness (an `ApplicationWindow`) used for
screenshots. Don't mount it.

Suggested `Store` additions (shell-owned, so they're not added here):

```qml
// Store.qml
property string currentProject: ""         // ProjectOverview
property string pendingWorkflowId: ""      // New agent dialog prefill
property string pendingRole: ""            // "orchestrator" when coming from a workflow
signal projectContextRequested(string path)
function openProject(path) { currentProject = path; view = "project" }
function openWorkflows()   { view = "workflows" }
```

---

## 1. ProjectGroupHeader (+ ProjectContextMenu): sidebar

This replaces `ProjectHeader` in `Sidebar.qml`. Group by **`App.workspace.projects`**,
which is keyed by git root and includes pinned projects that have no agents. Put each
agent under the project whose path equals `agent.projectPath`. The header persists its
collapsed state under `Store` key `"proj:<path>"`, the same key `ProjectHeader` and
`AgentRow` already use.

| Property / signal | Meaning |
|---|---|
| `project` | map from `App.workspace.projects` |
| `expanded` | bound to `!Store.isCollapsed(collapseKey)`. Set `collapseKey: ""` to own the state locally |
| `toggled(bool expanded)` | |
| `newAgentRequested(path)` | "+" button or "New agent here…" |
| `editContextRequested(path)` | context indicator or "Project context…" |
| `workflowBuilderRequested(path)` | "Build a workflow for this project…" |
| `overviewRequested(path)` | "Open project overview" |
| `agentStarted(agent)` | an improvement search started (it is already opened via `Store.openAgent`) |

```qml
// Sidebar.qml, inside the tree model: rows.push({type:"project", project: p, …})
Component {
    id: projC
    ProjectGroupHeader {
        project: slot.modelData.project
        onNewAgentRequested: (p) => Store.requestNewAgent(p)
        onEditContextRequested: (p) => Store.projectContextRequested(p)
        onWorkflowBuilderRequested: (p) => { Store.openWorkflows(); workflowsPage.draftForProject(p) }
        onOverviewRequested: (p) => Store.openProject(p)
    }
}
```

`ProjectContextMenu` can also be used on its own, for example on a project card.
It takes `projectPath` (and optionally `project`), plus `showOverviewItem` and
`openStartedAgents` (default true). It emits the same five signals. "Improvement
search ▸ Claude Code / Command Code ▸ Default model | favourites" calls
`App.startImprovementSearch()` directly and toasts. Pin/Unpin, Open shell here and
Copy path are handled internally.

```qml
ProjectContextMenu { id: projMenu; projectPath: someCard.path; onOverviewRequested: (p) => Store.openProject(p) }
MouseArea { acceptedButtons: Qt.RightButton; onClicked: projMenu.popup() }
```

## 2. ProjectContextDialog: once, in Main.qml

`openFor(path)` loads the context, Ctrl+S saves and keeps the dialog open, and Save
saves and closes. It emits `saved(path)`.

```qml
ProjectContextDialog { id: projectContextDialog }
Connections { target: Store; function onProjectContextRequested(p) { projectContextDialog.openFor(p) } }
```

## 3. WorkflowsPage: a full-page view (`Store.view === "workflows"`)

Mount it next to `MissionControl` and `AgentView` in `Main.qml`. Open it from a
sidebar `NavItem` (icon `workflow`, under "Grab session"), from a command-palette
action, and from the project menu.

| API | |
|---|---|
| `useWorkflowRequested(id)` | "Use in new orchestrator…" (saves first if needed) |
| `agentStarted(agent)` | "Draft with AI" started a workflow-builder agent |
| `closeRequested()` | only when `showClose: true` |
| `draftForProject(path)` | open the AI panel with this project preselected |
| `select(id)`, `newWorkflow()` | programmatic navigation |

```qml
WorkflowsPage {
    id: workflowsPage
    anchors.fill: parent
    visible: Store.view === "workflows"
    onAgentStarted: (a) => Store.openAgent(a)
    onUseWorkflowRequested: (id) => {
        Store.pendingWorkflowId = id
        Store.pendingRole = "orchestrator"
        Store.requestNewAgent(App.defaultCwd)
    }
}
NavItem { iconName: "workflow"; text: "Workflows"; active: Store.view === "workflows"; onClicked: Store.openWorkflows() }
```

## 4. ProjectOverview: a full-page view (`Store.view === "project"`)

Open it from `ProjectGroupHeader` / `ProjectContextMenu` ("Open project overview"), and
from the command palette ("Open project: <name>" for each `App.workspace.projects`
entry). It refreshes branches when it becomes visible and every 10 s while visible.

| API | |
|---|---|
| `projectPath` | any directory inside the project (it is normalised with `projectFor`) |
| `editContextRequested(path)` | context chip, or the "⋯" menu |
| `newAgentRequested(path)`, `workflowBuilderRequested(path)` | from the "⋯" menu |
| `manageWorkflowsRequested()` | "Edit workflows →" in the team form |
| `agentStarted(agent)` | a feature team (orchestrator) was created |
| `agentOpened(agent)` | a card, worker chip or row was clicked (it already calls `Store.openAgent`) |
| `autoRefresh`, `branches` | turn polling off or inject rows (previews) |

```qml
ProjectOverview {
    anchors.fill: parent
    visible: Store.view === "project"
    projectPath: Store.currentProject
    onEditContextRequested: (p) => projectContextDialog.openFor(p)
    onNewAgentRequested: (p) => Store.requestNewAgent(p)
    onWorkflowBuilderRequested: (p) => { Store.openWorkflows(); workflowsPage.draftForProject(p) }
    onManageWorkflowsRequested: Store.openWorkflows()
    onAgentStarted: (a) => Store.openAgent(a)
}
```

The "New feature team…" form calls `App.createAgent({engine, model, role: "orchestrator",
cwd, prompt, workflowId, workerPolicy, confirmSpawns, isolation, permissionMode})`.
Merge and Delete call `mergeBranch` / `deleteBranch`. A conflict shows the git output in
an inline panel and an error toast.

## 5. New agent dialog: WorkflowPicker, IsolationToggle, WorkerPolicyEditor

```qml
// NewAgentDialog.qml (after "Working directory")
FormRow {
    visible: dlg.role === "orchestrator"
    label: "Workflow"; hint: "optional"
    WorkflowPicker { id: wfPicker; onManageRequested: { dlg.close(); Store.openWorkflows() } }
}
WorkerPolicyEditor { id: policyEditor; visible: dlg.role === "orchestrator"; compact: true }
IsolationToggle { id: isoToggle; cwd: dirCombo.editText; agentName: nameField.text || nameField.placeholderText }

// onAboutToShow: wfPicker.workflowId = Store.pendingWorkflowId; if (Store.pendingRole) role = Store.pendingRole; clear both
// create():
App.createAgent({ …,
    workflowId: dlg.role === "orchestrator" ? wfPicker.workflowId : "",
    workerPolicy: dlg.role === "orchestrator" ? policyEditor.policy : ({}),
    confirmSpawns: policyEditor.confirmSpawns,
    isolation: isoToggle.isolation })          // "worktree" | ""
```

* **WorkflowPicker** has `workflowId` (read/write), `showPreview`, `showManageLink`, and
  the signals `picked(id)` and `manageRequested()`.
* **IsolationToggle** has `cwd` (`~` allowed), `agentName`, `checked`, and the read-only
  `isolation` and `isGit`. When `cwd` isn't in a git repo it is disabled and shows a
  tooltip. It isolates the agent itself. Workers get worktrees when the orchestrator
  passes `isolation` to `spawn_agent`, and a workflow can tell it to do that.
* **WorkerPolicyEditor** has `policy` ({engine: [models]}; `{}` = no restriction),
  `agent` (live mode reads and writes `agent.workerPolicy` and `agent.confirmSpawns`),
  `compact` (a one-line summary that expands), `confirmSpawns`, `showConfirmSwitch`, the
  read-only `summary`, and the signals `edited(policy)` and `confirmSpawnsEdited(on)`.
  For live edits on an orchestrator (agent header or inspector Details), use:

```qml
WorkerPolicyEditor { agent: App.currentAgent; compact: true; visible: App.currentAgent && App.currentAgent.role === "orchestrator" }
```

## 6. WorktreeChip: agent header and inspector

The chip hides itself when the agent has no worktree. Its menu has: Copy worktree
path, Copy branch name, Open shell in worktree, and Remove worktree… The remove
confirmation stops a running agent first and offers "Force remove" when git refuses.

```qml
// AgentHeader.qml meta chips row
WorktreeChip { agent: h.agent }
```

API: `agent`, `removed` (set after a successful removal), `requestRemove()`, and the
signal `worktreeRemoved(path)`.

## 7. BtwPanel / BtwPopover: "btw" side questions

Option A is an inspector tab, best for long Q&A:
```qml
// Inspector.qml: add { value: "btw", label: "Btw", icon: "message-circle-question" } and a stack page
BtwPanel { agent: insp.agent }
```
Option B is a popover from an agent-header button:
```qml
BtwPopover { id: btwPop; agent: h.agent }
IconBtn { id: btwBtn; iconName: "message-circle-question"; tip: "Ask a side question"; shortcut: "Ctrl+Shift+B"
          onClicked: btwPop.openBelow(btwBtn) }
```
BtwPanel has `agent`, `showClose`, `showHeader`, the read-only `pendingCount`,
`focusInput()`, and the signal `closeRequested()`. Enter asks the question.

## 8. Settings: FavouriteModelsEditor + ModelTiersEditor

Put both in the Settings "Models" tab. `FavouriteModelsEditor` replaces the chip editor
there and adds reordering. Each editor scrolls inside the tab's Flickable.

```qml
FavouriteModelsEditor { Layout.fillWidth: true }                // signal changed(engine, models); bumps Store.favRev
SectionHeader { Layout.fillWidth: true; Layout.topMargin: 12; text: "Model tiers" }
ModelTiersEditor { Layout.fillWidth: true }                      // signal changed(engine, model, tier)
```

Both editors take `engines` (default `["claude","cmd"]`) and `showIntro`.

## 9. SpawnConfirmPanel: worker proposals waiting for the user

**Agent view, above the composer.** Show it for the current orchestrator:
```qml
// AgentView.qml, directly above Composer, same max width as the composer
SpawnConfirmPanel {
    Layout.fillWidth: true
    Layout.maximumWidth: Theme.contentMax
    Layout.alignment: Qt.AlignHCenter
    orchestratorId: view.agent ? view.agent.id : ""
    autoHide: true                // hidden unless agent.pendingSpawns > 0
}
```

**Mission Control, "Needs your attention".** Use one card for the whole queue, or one
per orchestrator:
```qml
SpawnConfirmPanel { Layout.fillWidth: true; orchestratorId: "" }
```

**Sidebar badge.** In `AgentRow` use
`CountBadge { count: agent.pendingSpawns; tint: Theme.warning; iconName: "users" }`.
`App.notify(…, "attention")` already fires a toast when a batch arrives, and clicking
the toast opens the orchestrator.

API: `orchestratorId` (`""` = all), `autoHide`, `maxListHeight` (the list scrolls past
it), the read-only `pendingCount`, and `openChangeAll()`. Every action calls
`App.spawnQueue` directly: `setChoice`, `setChoiceForAll`, `setEffort`, `setEffortForAll`, `accept`, `reject(id, reason)`,
`acceptAll`, `rejectAll`.

## 10. Small reusable pieces

* **TierBadge** has `tier` (god|great|medium|ok|bad|""), `dense` (one letter), and
  `showUnrated`.
* **TierPicker** is a dropdown of tiers with hints. It has `tier` and `allowUnrated`, and
  the signal `picked(tier)`.
* **TierModelMenu** is a popup listing `[{engine, model, tier, rank, allowed?}]` grouped by tier,
  with entries where `allowed === false` in a trailing "Outside the allowed workers" section (the
  user may still pick one: the whitelist only binds the orchestrator).
  It has `currentEngine/Model`, `proposedEngine/Model`, `openUnder(item, alignRight)`,
  and the signal `chosen(engine, model)`. Use it for an orchestrator's model chip, for
  example `models: App.workerModelMenu(agent, true)`.
* **ConfirmActionDialog** is a small destructive-action confirm built on `ModalDialog`.
  It has `message`, `detail`, `error`, `confirmText`, `altText`, `danger`, and the
  signals `confirmed()` and `altConfirmed()`.

## Keyboard summary (add to Settings → Shortcuts)

| Where | Keys |
|---|---|
| Project context dialog | Ctrl+S save (stays open) |
| Workflows page | Ctrl+S save · Ctrl+Enter in "Goal" starts drafting |
| Project overview form | Ctrl+Enter starts the feature team |
| Btw panel | Enter asks · Esc clears / closes |
