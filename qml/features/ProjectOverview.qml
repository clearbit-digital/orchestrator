pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Project-level orchestration page for one project: start whole feature teams
// (orchestrator + workers) while everything else keeps running, see every team in
// flight, and integrate their orch/* branches (ahead/behind, merge, delete).
Rectangle {
    id: ov
    property string projectPath: ""
    property bool autoRefresh: true          // poll branches every ~10 s while visible
    property var branches: []                // App.workspace.branches(root) (assignable for previews)
    property bool formOpen: false
    property string mergeError: ""
    property string mergeErrorBranch: ""
    property string mergingBranch: ""        // git merge running for this branch
    property date lastRefresh: new Date(0)

    signal editContextRequested(string path)
    signal newAgentRequested(string path)
    signal workflowBuilderRequested(string path)
    signal manageWorkflowsRequested()
    signal agentStarted(var agent)
    signal agentOpened(var agent)

    color: Theme.paneBg

    component Head: Text {
        color: Theme.textFaint
        font.pixelSize: 10
        font.weight: Font.DemiBold
        font.letterSpacing: 0.9
    }

    readonly property string root: projectPath !== "" ? App.workspace.projectFor(projectPath) : ""
    readonly property var info: {
        const list = App.workspace.projects
        for (let i = 0; i < list.length; ++i)
            if (list[i].path === root) return list[i]
        return null
    }
    readonly property string name: info && info.name ? info.name : (Ui.fileName(root) || root)
    readonly property string gitBranch: info ? (info.branch || "") : App.workspace.gitBranch(root)
    readonly property bool isGit: info ? info.isGit === true : gitBranch !== ""
    readonly property bool hasContext: info ? info.hasContext === true : false

    property int rev: 0
    Connections {
        target: App.agents
        function onCountChanged() { ov.rev++ }
        function onModelReset() { ov.rev++ }
    }
    readonly property var agents: agentsIn(root, rev)
    readonly property var orchestrators: agents.filter(a => a.role === "orchestrator")
    readonly property var others: agents.filter(a => a.role !== "orchestrator"
                                                 && !(a.role === "worker" && agents.some(o => o.id === a.parentId)))
    readonly property int busyCount: agents.filter(a => a.busy).length
    readonly property real cost: agents.reduce((s, a) => s + a.costUsd, 0)

    function agentsIn(path, r) {
        const out = []
        for (let i = 0; i < App.agents.count; ++i) {
            const a = App.agents.at(i)
            if (a && a.projectPath === path) out.push(a)
        }
        return out
    }
    function workersOf(orch) { return agents.filter(a => a.parentId === orch.id) }
    function workflowName(id) {
        if (!id) return ""
        const w = App.workspace.workflow(id)
        return w && w.name ? w.name : ""
    }
    function openAgent(a) {
        Store.openAgent(a)
        agentOpened(a)
    }
    // git runs off the GUI thread; results arrive via branchesReady / the callbacks below.
    function refresh() {
        if (!autoRefresh || root === "") return
        if (!isGit) { branches = []; return }
        App.workspace.refreshBranches(root)
    }
    Connections {
        target: ov.autoRefresh ? App.workspace : null
        function onBranchesReady(path, list) {
            if (path !== ov.root) return
            ov.branches = list
            ov.lastRefresh = new Date()
        }
    }
    function merge(b) {
        if (mergingBranch !== "") return
        mergingBranch = b.branch
        App.workspace.mergeBranch(root, b.branch, (err, cleaned) => {
            ov.mergingBranch = ""
            if (err !== "") {
                ov.mergeError = err
                ov.mergeErrorBranch = b.branch
                Store.toast("Merge failed — aborted", b.branch + " could not be merged cleanly", "", "error")
            } else {
                ov.mergeError = ""
                Store.toast("Branch merged", b.branch + " → " + (ov.gitBranch || "current branch")
                            + (cleaned ? " · branch and worktree removed" : ""), "", "success")
            }
            ov.refresh()
        })
    }
    function cleanupMerged() {
        App.workspace.cleanupMerged(root, r => {
            const n = (r.removed || []).length
            const skipped = r.skipped || []
            if (n > 0)
                Store.toast("Cleaned up " + Fmt.plural(n, "merged branch", "merged branches"),
                            (r.removed || []).join(", ") + (skipped.length > 0 ? " · kept " + skipped.length + " still in use" : ""), "", "success")
            else if (skipped.length > 0)
                Store.toast("Nothing removed", skipped.map(x => x.branch + ": " + x.reason).join("\n"), "", "info")
            ov.refresh()
        })
    }
    function startTeam() {
        const desc = featureArea.text.trim()
        if (desc === "" || !teamEngineOk) return
        const a = App.createAgent({
            engine: teamEngine,
            role: "orchestrator",
            name: teamName.text.trim(),
            cwd: root,
            model: teamModel.editText.trim(),
            permissionMode: App.defaultPermissionMode(teamEngine, "orchestrator"),
            prompt: desc,
            workflowId: wfPicker.workflowId,
            workerPolicy: policyEditor.policy,
            confirmSpawns: policyEditor.confirmSpawns,
            isolation: isoToggle.isolation
        })
        if (!a) {
            Store.toast("Couldn't start the feature team", "", "", "error")
            return
        }
        formOpen = false
        featureArea.text = ""
        teamName.text = ""
        Store.toast("Feature team started", a.name + " is planning the work", a.id, "success")
        agentStarted(a)
    }

    property string teamEngine: App.claudeAvailable || !App.cmdAvailable ? "claude" : "cmd"
    readonly property bool teamEngineOk: App.engineAvailable(teamEngine)

    onVisibleChanged: if (visible) refresh()
    onRootChanged: { mergeError = ""; if (visible) refresh() }   // hidden: refreshed when shown
    Component.onCompleted: refresh()
    Timer {
        interval: 10000
        repeat: true
        running: ov.visible && ov.autoRefresh && ov.isGit
        onTriggered: ov.refresh()
    }
    Shortcut {
        enabled: ov.visible && ov.formOpen
        sequences: ["Ctrl+Return", "Ctrl+Enter"]
        onActivated: ov.startTeam()
    }

    ProjectContextMenu {
        id: projMenu
        projectPath: ov.root
        showOverviewItem: false
        onNewAgentRequested: (p) => ov.newAgentRequested(p)
        onEditContextRequested: (p) => ov.editContextRequested(p)
        onWorkflowBuilderRequested: (p) => ov.workflowBuilderRequested(p)
        onAgentStarted: (a) => ov.agentStarted(a)
    }

    ConfirmActionDialog {
        id: deleteDialog
        property var b: null
        readonly property bool force: b ? !b.merged : false
        title: force ? "Delete unmerged branch?" : "Delete branch?"
        message: !b ? "" : force
            ? "<b>" + Ui.escapeHtml(b.branch) + "</b> has " + Fmt.plural(b.ahead, "commit") + " that aren't in "
              + Ui.escapeHtml(ov.gitBranch || "the current branch") + ". Deleting it loses them."
            : "<b>" + Ui.escapeHtml(b.branch) + "</b> is fully merged. Its worktree (if any) is removed too."
        detail: b && b.worktreePath ? b.worktreePath : ""
        confirmText: force ? "Force delete" : "Delete branch"
        confirmIcon: "trash"
        altText: force ? "" : "Force delete"
        property bool running: false
        function run(f) {
            if (running) return
            running = true
            const branch = b.branch
            App.workspace.deleteBranch(ov.root, branch, f, err => {
                running = false
                if (err !== "") { error = err; return }
                Store.toast("Branch deleted", branch, "", "success")
                close()
                ov.refresh()
            })
        }
        onConfirmed: run(force)
        onAltConfirmed: run(true)
    }

    Flickable {
        id: flick
        anchors.fill: parent
        contentHeight: page.implicitHeight + 64
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}

        ColumnLayout {
            id: page
            x: Math.max(32, (flick.width - width) / 2)
            y: 28
            width: Math.min(1120, flick.width - 64)
            spacing: 24

            // ---- header --------------------------------------------------------------
            RowLayout {
                Layout.fillWidth: true
                spacing: 14
                Rectangle {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: 46
                    Layout.preferredHeight: 46
                    radius: Theme.rad(12)
                    color: Theme.surfaceRaised
                    border.color: Theme.borderStrong
                    Icon { anchors.centerIn: parent; name: "folder-open"; size: 22; color: Theme.textSecondary }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Text {
                            Layout.fillWidth: true
                            Layout.maximumWidth: Math.ceil(implicitWidth)
                            elide: Text.ElideRight
                            text: ov.name
                            color: Theme.text
                            font.pixelSize: 22
                            font.weight: Font.DemiBold
                            font.letterSpacing: -0.4
                        }
                        Rectangle {
                            visible: ov.gitBranch !== ""
                            implicitWidth: brRow.implicitWidth + 14
                            implicitHeight: 22
                            radius: Theme.rad(6)
                            color: Theme.alpha("#ffffff", 0.04)
                            border.color: Theme.border
                            Row {
                                id: brRow
                                anchors.centerIn: parent
                                spacing: 5
                                Icon { name: "git-branch"; size: 12; color: Theme.textMuted; anchors.verticalCenter: parent.verticalCenter }
                                Text {
                                    width: Math.min(implicitWidth, 260)
                                    elide: Text.ElideMiddle
                                    text: ov.gitBranch
                                    color: Theme.textSecondary
                                    font.pixelSize: 12
                                    font.family: Theme.fontMono
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                        }
                        Badge {
                            visible: !ov.isGit && ov.root !== ""
                            text: "Not a git repo"
                            tint: Theme.textMuted
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            id: pathText
                            Layout.fillWidth: true
                            Layout.maximumWidth: Math.ceil(implicitWidth)
                            Layout.minimumWidth: Math.min(implicitWidth, 80)
                            elide: Text.ElideMiddle
                            text: App.shortenPath(ov.root)
                            color: pathMa.containsMouse ? Theme.textSecondary : Theme.textFaint
                            font.pixelSize: 12
                            font.family: Theme.fontMono
                            MouseArea {
                                id: pathMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    App.copyToClipboard(ov.root)
                                    Store.toast("Path copied", App.shortenPath(ov.root), "", "success")
                                }
                            }
                            Tip { visible: pathMa.containsMouse; text: "Copy path" }
                        }
                        Text { text: "·"; color: Theme.textFaint; font.pixelSize: 12 }
                        Text {
                            Layout.fillWidth: true
                            Layout.maximumWidth: Math.ceil(implicitWidth)
                            elide: Text.ElideRight
                            text: Fmt.plural(ov.orchestrators.length, "feature team") + " · " + Fmt.plural(ov.agents.length, "agent")
                                  + (ov.busyCount > 0 ? " · " + ov.busyCount + " working" : "") + " · " + Fmt.cost(ov.cost)
                            color: Theme.textMuted
                            font.pixelSize: 12
                        }
                        Item { Layout.fillWidth: true }
                    }
                }
                ChipButton {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 4
                    iconName: "book-open"
                    tint: ov.hasContext ? Theme.accent : Theme.textMuted
                    text: ov.hasContext ? "Project context" : "Add project context"
                    tip: "Shared notes injected into every agent in " + ov.name
                    onClicked: ov.editContextRequested(ov.root)
                }
                IconBtn {
                    id: moreBtn
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 2
                    iconName: "more"
                    tip: "Project actions"
                    active: projMenu.visible
                    onClicked: projMenu.popup(moreBtn, 0, moreBtn.height + 4)
                }
                Btn {
                    Layout.alignment: Qt.AlignTop
                    variant: ov.formOpen ? "secondary" : "primary"
                    iconName: ov.formOpen ? "x" : "network"
                    text: ov.formOpen ? "Close" : "New feature team…"
                    onClicked: {
                        ov.formOpen = !ov.formOpen
                        if (ov.formOpen) Qt.callLater(() => featureArea.area.forceActiveFocus())
                    }
                }
            }

            // ---- new feature team ---------------------------------------------------------
            Rectangle {
                visible: ov.formOpen
                Layout.fillWidth: true
                implicitHeight: formCol.implicitHeight + 36
                radius: Theme.r5
                color: Theme.surface
                border.color: Theme.alpha(Theme.orch, 0.38)
                Rectangle {
                    x: 1
                    y: 1
                    width: parent.width - 2
                    height: 2
                    radius: Theme.rad(1)
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0; color: Theme.alpha(Theme.orchA, 0.9) }
                        GradientStop { position: 1; color: Theme.alpha(Theme.orchB, 0.6) }
                    }
                }
                ColumnLayout {
                    id: formCol
                    x: 20
                    y: 18
                    width: parent.width - 40
                    spacing: 16

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        EngineMark { engine: ov.teamEngine; role: "orchestrator"; size: 30 }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text { text: "New feature team"; color: Theme.text; font.pixelSize: 15; font.weight: Font.DemiBold }
                            Text {
                                Layout.fillWidth: true
                                text: "An orchestrator plans the feature, spawns its own workers and integrates their work — everything else in " + ov.name + " keeps running."
                                color: Theme.textMuted
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }
                    }

                    FormRow {
                        label: "Feature"
                        AreaField {
                            id: featureArea
                            Layout.fillWidth: true
                            minHeight: 92
                            maxHeight: 200
                            placeholderText: "Describe the feature: what it should do, constraints, how you'll know it's done…"
                            onSubmitted: ov.startTeam()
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
                                id: teamName
                                Layout.fillWidth: true
                                placeholderText: "e.g. oauth-login"
                            }
                        }
                        FormRow {
                            Layout.preferredWidth: 1
                            label: "Orchestrator"
                            Segmented {
                                Layout.fillWidth: true
                                options: [
                                    { value: "claude", label: "Claude Code", icon: "glyph-cc", tint: Theme.cc, enabled: App.claudeAvailable },
                                    { value: "cmd", label: "Command Code", icon: "glyph-cmd", tint: Theme.cmd, enabled: App.cmdAvailable },
                                    { value: "cursor", label: "Cursor", icon: "glyph-cursor", tint: Theme.cursor, enabled: App.cursorAvailable },
                                    { value: "codex", label: "Codex", icon: "glyph-codex", tint: Theme.codex, enabled: App.codexAvailable },
                                    { value: "opencode", label: "OpenCode", icon: "glyph-opencode", tint: Theme.opencode, enabled: App.opencodeAvailable }
                                ].concat(App.ollamaAvailable ? [{ value: "ollama", label: "Ollama", icon: "glyph-ollama", tint: Theme.ollama }] : [])
                                value: ov.teamEngine
                                onActivated: (v) => { ov.teamEngine = v; teamModel.currentIndex = 0; teamModel.editText = "" }
                            }
                        }
                        FormRow {
                            Layout.preferredWidth: 1
                            label: "Model"
                            Combo {
                                id: teamModel
                                Layout.fillWidth: true
                                editable: true
                                mono: true
                                readonly property var favs: ov.favsOf(ov.teamEngine, Store.favRev)
                                model: [""].concat(favs)
                                labelFn: (v) => v === "" ? "Default" : v
                                hintFn: (v) => v === "" ? "Engine default" : [favs.indexOf(v) >= 0 ? "★ Favourite" : "", App.isFreeModel(ov.teamEngine, v) ? "Free" : ""].filter(x => x !== "").join("  ·  ")
                                placeholder: "Default model"
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 16
                        FormRow {
                            Layout.preferredWidth: 1
                            Layout.alignment: Qt.AlignTop
                            label: "Workflow"
                            hint: "how the team works"
                            WorkflowPicker {
                                id: wfPicker
                                onManageRequested: ov.manageWorkflowsRequested()
                            }
                        }
                        ColumnLayout {
                            Layout.preferredWidth: 1
                            Layout.fillWidth: true
                            Layout.alignment: Qt.AlignTop
                            spacing: 10
                            WorkerPolicyEditor {
                                id: policyEditor
                                compact: true
                            }
                            IsolationToggle {
                                id: isoToggle
                                cwd: ov.root
                                agentName: teamName.text.trim() || "orchestrator"
                                note: "Applies to the orchestrator. Workers get their own worktrees when the workflow says so."
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Kbd { keys: "Ctrl+Enter" }
                        Text { Layout.fillWidth: true; text: "to start"; color: Theme.textFaint; font.pixelSize: 12 }
                        Btn { text: "Cancel"; variant: "ghost"; onClicked: ov.formOpen = false }
                        Btn {
                            variant: "primary"
                            iconName: "network"
                            text: "Start feature team"
                            enabled: featureArea.text.trim() !== "" && ov.teamEngineOk
                            onClicked: ov.startTeam()
                        }
                    }
                }
            }

            // ---- features in flight ---------------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 10
                SectionHeader {
                    Layout.fillWidth: true
                    text: "Features in flight"
                    detail: ov.orchestrators.length > 0 ? String(ov.orchestrators.length) : ""
                }

                Rectangle {
                    visible: ov.orchestrators.length === 0
                    Layout.fillWidth: true
                    implicitHeight: 128
                    radius: Theme.r4
                    color: "transparent"
                    border.color: Theme.border
                    EmptyState {
                        anchors.centerIn: parent
                        width: 420
                        iconName: "network"
                        title: "No feature teams running"
                        body: "Start a feature team to have an orchestrator plan and build something end to end while you keep working on other things."
                    }
                }

                GridLayout {
                    visible: ov.orchestrators.length > 0
                    Layout.fillWidth: true
                    columns: page.width > 860 ? 2 : 1
                    columnSpacing: 12
                    rowSpacing: 12
                    Repeater {
                        model: ov.orchestrators
                        delegate: MouseArea {
                            id: fc
                            required property var modelData
                            readonly property var orch: modelData
                            readonly property var workers: ov.workersOf(orch)
                            readonly property string wfName: ov.workflowName(orch.workflowId)
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            Layout.fillHeight: true
                            implicitHeight: fcCol.implicitHeight + 28
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: ov.openAgent(fc.orch)

                            Rectangle {
                                anchors.fill: parent
                                radius: Theme.r4
                                color: fc.containsMouse ? Theme.surfaceHover : Theme.surface
                                border.color: fc.orch.status === "waiting" ? Theme.alpha(Theme.warning, 0.45)
                                            : fc.containsMouse ? Theme.borderStrong : Theme.border
                                Behavior on color { ColorAnimation { duration: Theme.durFast } }
                            }

                            ColumnLayout {
                                id: fcCol
                                x: 14
                                y: 14
                                width: parent.width - 28
                                spacing: 10

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10
                                    EngineMark { engine: fc.orch.engine; role: "orchestrator"; size: 30 }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 1
                                        Text {
                                            Layout.fillWidth: true
                                            text: fc.orch.title || fc.orch.name
                                            color: Theme.text
                                            font.pixelSize: 14
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: [fc.orch.title ? fc.orch.name : "", Fmt.shortModel(fc.orch.model),
                                                   fc.wfName !== "" ? "⟡ " + fc.wfName : ""].filter(s => s !== "").join(" · ")
                                            color: Theme.textFaint
                                            font.pixelSize: 12
                                            elide: Text.ElideRight
                                        }
                                    }
                                    Rectangle {
                                        Layout.alignment: Qt.AlignTop
                                        implicitHeight: 22
                                        implicitWidth: stRow.implicitWidth + 16
                                        radius: Theme.rad(11)
                                        color: Theme.alpha(Theme.statusColor(fc.orch.status), 0.1)
                                        Row {
                                            id: stRow
                                            anchors.centerIn: parent
                                            spacing: 6
                                            StatusDot { status: fc.orch.status; size: 7; anchors.verticalCenter: parent.verticalCenter }
                                            Text {
                                                text: Theme.statusLabel(fc.orch.status)
                                                color: Theme.statusColor(fc.orch.status)
                                                font.pixelSize: 12
                                                font.weight: Font.DemiBold
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                        }
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    visible: text !== ""
                                    text: Fmt.oneLine(fc.orch.summary || fc.orch.task || fc.orch.statusText || "")
                                    color: Theme.textSecondary
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 2
                                    elide: Text.ElideRight
                                    lineHeight: 1.2
                                }

                                // workers
                                Flow {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Repeater {
                                        model: fc.workers
                                        delegate: AbstractButton {
                                            id: wchip
                                            required property var modelData
                                            implicitHeight: 24
                                            implicitWidth: wRow.implicitWidth + 16
                                            hoverEnabled: true
                                            onClicked: ov.openAgent(wchip.modelData)
                                            background: Rectangle {
                                                radius: Theme.rad(12)
                                                color: wchip.hovered ? Theme.surfaceActive : Theme.alpha("#ffffff", 0.03)
                                                border.color: wchip.hovered ? Theme.borderStrong : Theme.border
                                            }
                                            contentItem: Item {
                                                Row {
                                                    id: wRow
                                                    anchors.centerIn: parent
                                                    spacing: 6
                                                    StatusDot { status: wchip.modelData.status; size: 6; anchors.verticalCenter: parent.verticalCenter }
                                                    Text {
                                                        width: Math.min(implicitWidth, 180)
                                                        elide: Text.ElideRight
                                                        text: wchip.modelData.name
                                                        color: Theme.textSecondary
                                                        font.pixelSize: 12
                                                        anchors.verticalCenter: parent.verticalCenter
                                                    }
                                                    Text {
                                                        text: Theme.engineShort(wchip.modelData.engine)
                                                        color: Theme.engineColor(wchip.modelData.engine)
                                                        font.pixelSize: 10
                                                        font.weight: Font.DemiBold
                                                        anchors.verticalCenter: parent.verticalCenter
                                                    }
                                                }
                                            }
                                            Tip {
                                                visible: wchip.hovered
                                                text: Theme.statusLabel(wchip.modelData.status) + (wchip.modelData.statusText ? " · " + wchip.modelData.statusText : "")
                                            }
                                        }
                                    }
                                    Text {
                                        visible: fc.workers.length === 0
                                        text: "No workers yet"
                                        color: Theme.textFaint
                                        font.pixelSize: 12
                                        height: 24
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    Rectangle {
                                        visible: fc.orch.pendingSpawns > 0
                                        implicitHeight: 24
                                        implicitWidth: psRow.implicitWidth + 16
                                        width: implicitWidth
                                        height: implicitHeight
                                        radius: Theme.rad(12)
                                        color: Theme.alpha(Theme.warning, 0.1)
                                        border.color: Theme.alpha(Theme.warning, 0.35)
                                        Row {
                                            id: psRow
                                            anchors.centerIn: parent
                                            spacing: 5
                                            Icon { name: "shield-alert"; size: 12; color: Theme.warning; anchors.verticalCenter: parent.verticalCenter }
                                            Text {
                                                text: fc.orch.pendingSpawns + " proposed — review"
                                                color: Theme.warning
                                                font.pixelSize: 12
                                                anchors.verticalCenter: parent.verticalCenter
                                            }
                                        }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    WorktreeChip { agent: fc.orch }
                                    Item { Layout.fillWidth: true }
                                    Text {
                                        text: Fmt.cost(fc.orch.costUsd + fc.workers.reduce((s, w) => s + w.costUsd, 0))
                                        color: Theme.textSecondary
                                        font.pixelSize: 12
                                        font.family: Theme.fontMono
                                    }
                                    Text { text: "·"; color: Theme.textFaint; font.pixelSize: 12 }
                                    Text {
                                        text: Fmt.ago(fc.orch.lastActivity)
                                        color: Theme.textFaint
                                        font.pixelSize: 12
                                    }
                                }
                            }
                        }
                    }
                }

                // other agents in the project
                SectionHeader {
                    visible: ov.others.length > 0
                    Layout.fillWidth: true
                    Layout.topMargin: 8
                    text: "Other agents"
                    detail: String(ov.others.length)
                }
                Rectangle {
                    visible: ov.others.length > 0
                    Layout.fillWidth: true
                    implicitHeight: othersCol.implicitHeight
                    radius: Theme.r4
                    color: Theme.surface
                    border.color: Theme.border
                    clip: true
                    Column {
                        id: othersCol
                        width: parent.width
                        Repeater {
                            model: ov.others
                            delegate: MouseArea {
                                id: orow
                                required property var modelData
                                required property int index
                                width: othersCol.width
                                height: 42
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: ov.openAgent(orow.modelData)
                                Rectangle {
                                    anchors.fill: parent
                                    color: orow.containsMouse ? Theme.surfaceHover : "transparent"
                                }
                                Rectangle {
                                    visible: orow.index > 0
                                    x: 14
                                    width: parent.width - 28
                                    height: 1
                                    color: Theme.borderSoft
                                }
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 14
                                    spacing: 10
                                    StatusDot { status: orow.modelData.status; size: 7 }
                                    EngineMark { engine: orow.modelData.engine; role: orow.modelData.role; size: 20 }
                                    Text {
                                        Layout.maximumWidth: 260
                                        elide: Text.ElideRight
                                        text: orow.modelData.name
                                        color: Theme.text
                                        font.pixelSize: 13
                                        font.weight: Font.Medium
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: orow.modelData.title || orow.modelData.statusText || ""
                                        color: Theme.textMuted
                                        font.pixelSize: 12
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        text: Fmt.cost(orow.modelData.costUsd)
                                        color: Theme.textSecondary
                                        font.pixelSize: 12
                                        font.family: Theme.fontMono
                                    }
                                    Text {
                                        Layout.preferredWidth: 64
                                        horizontalAlignment: Text.AlignRight
                                        text: Fmt.ago(orow.modelData.lastActivity)
                                        color: Theme.textFaint
                                        font.pixelSize: 12
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ---- branches ------------------------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 10
                SectionHeader {
                    Layout.fillWidth: true
                    text: "Agent branches"
                    detail: ov.branches.length > 0 ? String(ov.branches.length) : ""
                    Text {
                        visible: ov.autoRefresh && Fmt.valid(ov.lastRefresh)
                        text: "updated " + Fmt.ago(ov.lastRefresh)
                        color: Theme.textFaint
                        font.pixelSize: 11
                        anchors.verticalCenter: parent.verticalCenter
                        rightPadding: 4
                    }
                    Btn {
                        readonly property int mergedCount: ov.branches.filter(x => x.merged).length
                        visible: mergedCount > 0
                        small: true
                        variant: "ghost"
                        iconName: "trash"
                        text: "Clean up merged (" + mergedCount + ")"
                        tipText: "Remove every merged orch/* branch and its worktree. Branches an agent is still working in are kept."
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: ov.cleanupMerged()
                    }
                    IconBtn {
                        boxSize: 22
                        iconSize: 13
                        iconName: "refresh"
                        tip: "Refresh"
                        enabled: ov.isGit
                        onClicked: ov.refresh()
                    }
                }

                // merge error
                Rectangle {
                    visible: ov.mergeError !== ""
                    Layout.fillWidth: true
                    implicitHeight: errCol.implicitHeight + 24
                    radius: Theme.r3
                    color: Theme.alpha(Theme.danger, 0.07)
                    border.color: Theme.alpha(Theme.danger, 0.32)
                    ColumnLayout {
                        id: errCol
                        x: 14
                        y: 12
                        width: parent.width - 28
                        spacing: 8
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Icon { name: "alert-triangle"; size: 15; color: Theme.danger }
                            Text {
                                Layout.fillWidth: true
                                textFormat: Text.StyledText
                                text: "Merging <b>" + Ui.escapeHtml(ov.mergeErrorBranch) + "</b> failed — the merge was aborted, your working tree is unchanged."
                                color: Theme.text
                                font.pixelSize: 13
                                wrapMode: Text.Wrap
                            }
                            IconBtn {
                                boxSize: 24
                                iconSize: 13
                                iconName: "x"
                                tip: "Dismiss"
                                onClicked: ov.mergeError = ""
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: Math.min(errText.implicitHeight + 16, 180)
                            radius: Theme.r2
                            color: Theme.bgInset
                            border.color: Theme.border
                            clip: true
                            Text {
                                id: errText
                                x: 10
                                y: 8
                                width: parent.width - 20
                                text: ov.mergeError
                                color: Theme.codeText
                                font.family: Theme.fontMono
                                font.pixelSize: 12
                                wrapMode: Text.WrapAnywhere
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: "Ask the branch's agent (or the orchestrator) to rebase onto " + (ov.gitBranch || "the current branch") + " and resolve the conflicts, then merge again."
                            color: Theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: ov.branches.length > 0 ? table.implicitHeight : branchesEmpty.implicitHeight + 40
                    radius: Theme.r4
                    color: Theme.surface
                    border.color: Theme.border
                    clip: true

                    EmptyState {
                        id: branchesEmpty
                        visible: ov.branches.length === 0
                        anchors.centerIn: parent
                        width: 460
                        iconName: "git-branch"
                        title: ov.isGit ? "No agent branches yet" : "Not a git repository"
                        body: ov.isGit ? "Agents started with their own worktree work on an orch/* branch. They show up here with merge status."
                                       : "Worktrees and branch integration need git."
                    }

                    Column {
                        id: table
                        visible: ov.branches.length > 0
                        width: parent.width
                        readonly property int wAgent: 140
                        readonly property int wStatus: 128
                        readonly property int wActions: 150
                        readonly property int wBranch: Math.min(280, Math.max(180, width * 0.27))

                        // heading
                        Item {
                            width: parent.width
                            height: 32
                            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 14
                                anchors.rightMargin: 10
                                spacing: 12
                                Head { Layout.preferredWidth: table.wBranch; text: "BRANCH" }
                                Head { Layout.preferredWidth: table.wAgent; text: "AGENT" }
                                Head { Layout.fillWidth: true; text: "LAST COMMIT" }
                                Head { Layout.preferredWidth: table.wStatus; text: "VS " + (ov.gitBranch || "HEAD").toUpperCase() }
                                Item { Layout.preferredWidth: table.wActions }
                            }
                        }

                        Repeater {
                            model: ov.branches
                            delegate: Item {
                                id: br
                                required property var modelData
                                required property int index
                                readonly property var agent: modelData.agentId ? App.agentById(modelData.agentId) : null
                                width: table.width
                                height: 50
                                HoverHandler { id: brHov }
                                Rectangle {
                                    anchors.fill: parent
                                    color: brHov.hovered ? Theme.alpha("#ffffff", 0.02) : "transparent"
                                }
                                Rectangle {
                                    visible: br.index > 0
                                    x: 14
                                    width: parent.width - 28
                                    height: 1
                                    color: Theme.borderSoft
                                }
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 10
                                    spacing: 12

                                    RowLayout {
                                        Layout.preferredWidth: table.wBranch
                                        Layout.maximumWidth: table.wBranch
                                        Layout.fillWidth: false
                                        spacing: 7
                                        Icon {
                                            name: "git-branch"
                                            size: 14
                                            color: br.modelData.merged ? Theme.textFaint : Theme.success
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: br.modelData.branch
                                            color: br.modelData.merged ? Theme.textMuted : Theme.text
                                            font.pixelSize: 12
                                            font.family: Theme.fontMono
                                            elide: Text.ElideMiddle
                                        }
                                    }
                                    Item {
                                        Layout.preferredWidth: table.wAgent
                                        Layout.preferredHeight: 24
                                        ChipButton {
                                            visible: br.modelData.agentName !== undefined && br.modelData.agentName !== ""
                                            anchors.verticalCenter: parent.verticalCenter
                                            x: -7
                                            width: Math.min(implicitWidth, parent.width + 7)
                                            text: br.modelData.agentName || ""
                                            iconName: "bot"
                                            tint: br.agent ? Theme.engineColor(br.agent.engine) : Theme.textMuted
                                            enabled: br.agent !== null
                                            onClicked: ov.openAgent(br.agent)
                                        }
                                        Text {
                                            visible: !br.modelData.agentName
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "—"
                                            color: Theme.textFaint
                                            font.pixelSize: 12
                                        }
                                    }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 1
                                        Text {
                                            Layout.fillWidth: true
                                            text: br.modelData.subject || ""
                                            color: Theme.textSecondary
                                            font.pixelSize: 12
                                            elide: Text.ElideRight
                                        }
                                        Text {
                                            Layout.fillWidth: true
                                            text: Fmt.ago(br.modelData.lastCommit) + (br.modelData.worktreePath ? " · worktree" : "")
                                            color: Theme.textFaint
                                            font.pixelSize: 11
                                            elide: Text.ElideRight
                                        }
                                    }
                                    RowLayout {
                                        Layout.preferredWidth: table.wStatus
                                        Layout.fillWidth: false
                                        spacing: 8
                                        Text {
                                            textFormat: Text.StyledText
                                            text: "<font color=\"" + (br.modelData.ahead > 0 ? Theme.success : Theme.textFaint) + "\">↑" + br.modelData.ahead
                                                  + "</font>  <font color=\"" + (br.modelData.behind > 0 ? Theme.warning : Theme.textFaint) + "\">↓" + br.modelData.behind + "</font>"
                                            font.pixelSize: 12
                                            font.family: Theme.fontMono
                                        }
                                        Badge {
                                            visible: br.modelData.merged
                                            text: "Merged"
                                            iconName: "check"
                                            tint: Theme.success
                                        }
                                    }
                                    RowLayout {
                                        Layout.preferredWidth: table.wActions
                                        Layout.fillWidth: false
                                        spacing: 4
                                        Item { Layout.fillWidth: true }
                                        Btn {
                                            visible: !br.modelData.merged
                                            small: true
                                            variant: "tinted"
                                            tint: Theme.success
                                            iconName: "git-fork"
                                            text: ov.mergingBranch === br.modelData.branch ? "Merging…" : "Merge"
                                            enabled: ov.mergingBranch === ""
                                            tipText: "git merge " + br.modelData.branch + " into " + (ov.gitBranch || "the current branch")
                                            onClicked: ov.merge(br.modelData)
                                        }
                                        IconBtn {
                                            boxSize: 26
                                            iconSize: 14
                                            iconName: "copy"
                                            tip: "Copy branch name"
                                            opacity: brHov.hovered ? 1 : 0.5
                                            onClicked: {
                                                App.copyToClipboard(br.modelData.branch)
                                                Store.toast("Branch copied", br.modelData.branch, "", "success")
                                            }
                                        }
                                        IconBtn {
                                            boxSize: 26
                                            iconSize: 14
                                            iconName: "trash"
                                            tip: br.modelData.merged ? "Delete branch…" : "Delete unmerged branch…"
                                            opacity: brHov.hovered ? 1 : 0.5
                                            hoverColor: Theme.alpha(Theme.danger, 0.14)
                                            iconColor: hovered ? Theme.danger : Theme.textMuted
                                            onClicked: {
                                                deleteDialog.b = br.modelData
                                                deleteDialog.open()
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // `rev` only makes bindings re-evaluate (favourites aren't notifiable)
    function favsOf(engine, rev) { return App.favouriteModels(engine) }
}
