pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQml.Models
import Orchestrator

// One backlog: header (start/pause/stop, expert, mode, run settings: engine · model · effort · in parallel, propose with AI, edit),
// progress, agents' proposals awaiting approval, quick add, filters and a drag-to-reorder item list with per-item actions.
//   BacklogView { backlogId: page.selectedId; onOpenAgentRequested: (id) => Store.openAgentId(id) }
Item {
    id: view
    property string backlogId: ""
    signal agentStarted(var agent)            // the AI planner agent (proposeItems)
    signal openAgentRequested(string agentId)
    signal openExpertRequested(string expertId)
    signal editRequested()

    property int rev: 0
    property var items: []
    property string filter: "all"             // all | proposed | open | done | failed
    property var expandedIds: ({})
    property bool detailsMode: false

    property var backlog: (rev, backlogId !== "" ? App.backlogs.backlog(backlogId) : ({}))   // summary
    readonly property var counts: backlog.counts || ({})
    readonly property int total: backlog.total || 0
    readonly property bool running: backlog.running === true
    readonly property int active: backlog.active || 0          // agents still working (also while paused)
    readonly property int proposedCount: counts.proposed || 0
    readonly property var expert: (rev, backlog.expertId ? App.workspace.expert(backlog.expertId) : ({}))
    readonly property bool hasExpert: expert.id !== undefined
    readonly property string engine: backlog.engine || "claude"
    // Engines to choose from: the installed ones, and the backlog's own even if it isn't.
    readonly property var engineChoices: ["claude", "cmd", "cursor", "codex", "opencode", "ollama"].filter(e => e === engine || App.engineAvailable(e))
    readonly property var effortChoices: [""].concat(App.effortLevels(engine, backlog.model || ""))
    // what its agents have spent (UsageLedger; includes agents that are gone)
    property int spendRev: 0
    readonly property string spentText: (spendRev, rev, backlogId !== "" ? Fmt.spent(App.backlogSpend(backlogId)) : "")
    readonly property int openCount: (counts.todo || 0) + (counts.running || 0)
    // every agent that worked for it (item agents incl. earlier attempts, planners), newest first —
    // finished ones are no longer in the sidebar, so this is the way back to them
    readonly property var agents: {
        if (App.agents.count < 0 || backlogId === "") return []
        const out = []
        for (let i = 0; i < App.agents.count; ++i) {
            const a = App.agents.at(i)
            if (a.backlogId === backlogId) out.push(a)
        }
        return out.sort((x, y) => (Number(y.startedAt) || 0) - (Number(x.startedAt) || 0))
    }
    readonly property var finishedAgents: agents.filter(a => !a.busy && a.pendingPermissions === 0
                                                         && App.backlogs.runningAgentIds.indexOf(a.id) < 0)
    readonly property var indexOf: {
        const m = {}
        for (let i = 0; i < items.length; ++i) m[items[i].id] = i
        return m
    }
    readonly property var shown: {
        switch (filter) {
        case "proposed": return items.filter(i => i.status === "proposed")
        case "open": return items.filter(i => i.status === "todo" || i.status === "running")
        case "done": return items.filter(i => i.status === "done")
        case "failed": return items.filter(i => i.status === "failed" || i.status === "skipped")
        default: return items
        }
    }

    function reload() { items = backlogId !== "" ? App.backlogs.items(backlogId) : [] }
    onBacklogIdChanged: {
        expandedIds = {}
        filter = "all"
        detailsMode = false
        reload()
    }
    Component.onCompleted: reload()

    Connections { target: App; function onDailySpendChanged() { view.spendRev++ } }
    Connections {
        target: App.backlogs
        function onItemsChanged(id) { if (id === view.backlogId) view.reload() }
        function onBacklogsChanged() { view.rev++ }
    }
    Connections {
        target: App.workspace
        function onExpertsChanged() { view.rev++ }
    }

    function isExpanded(id) { return expandedIds[id] === true }
    function toggle(id) {
        const e = Object.assign({}, expandedIds)
        e[id] = !e[id]
        expandedIds = e
    }
    function move(itemId, to) {
        to = Math.max(0, Math.min(items.length - 1, to))
        if (indexOf[itemId] !== to) App.backlogs.moveItem(backlogId, itemId, to)
    }
    function act(item, name) {
        const i = indexOf[item.id]
        switch (name) {
        case "approve": App.backlogs.approveItem(backlogId, item.id); break
        case "reject": App.backlogs.rejectItem(backlogId, item.id); break
        case "run": App.backlogs.runItem(backlogId, item.id); break
        case "retry":
            App.backlogs.retryItem(backlogId, item.id)
            if (!running) App.backlogs.runItem(backlogId, item.id)   // paused: retry right away
            break
        case "skip": App.backlogs.skipItem(backlogId, item.id); break
        case "unskip": App.backlogs.updateItem(backlogId, item.id, { status: "todo" }); break
        case "remove":
            App.backlogs.removeItem(backlogId, item.id)
            Store.toast("Item removed", item.title, "", "info")
            break
        case "openAgent": if (item.agentId) openAgentRequested(item.agentId); break
        case "top": move(item.id, 0); break
        case "up": move(item.id, i - 1); break
        case "down": move(item.id, i + 1); break
        case "bottom": move(item.id, items.length - 1); break
        }
    }
    function quickAdd() {
        const t = quickField.text.trim()
        if (t === "") return
        const d = detailsMode ? quickDetails.text.trim() : ""
        if (App.backlogs.addItems(backlogId, [{ title: t, details: d }]) > 0) {
            quickField.text = ""
            quickDetails.text = ""
            if (filter === "done" || filter === "failed") filter = "all"
            Qt.callLater(() => list.positionViewAtEnd())
        }
        quickField.forceActiveFocus()
    }
    function openPropose() { proposeDialog.openFor(backlogId) }
    function toggleRunning() {
        if (running) App.backlogs.pause(backlogId)
        else App.backlogs.start(backlogId)
    }
    function setRun(changes) { App.backlogs.updateBacklog(backlogId, changes) }
    onProposedCountChanged: if (proposedCount === 0 && filter === "proposed") filter = "all"

    ProposeItemsDialog {
        id: proposeDialog
        onAgentStarted: (a) => view.agentStarted(a)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- header ----------------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 20
            Layout.topMargin: 18
            spacing: 10
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    Text {
                        Layout.preferredWidth: implicitWidth
                        Layout.minimumWidth: Math.min(implicitWidth, 80)
                        text: view.backlog.name || ""
                        color: Theme.text
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                        font.letterSpacing: -0.2
                        elide: Text.ElideRight
                    }
                    Rectangle {
                        visible: view.running
                        implicitWidth: runRow.implicitWidth + 16
                        implicitHeight: 22
                        radius: Theme.rad(11)
                        color: Theme.alpha(Theme.busy, 0.12)
                        border.color: Theme.alpha(Theme.busy, 0.3)
                        Row {
                            id: runRow
                            anchors.centerIn: parent
                            spacing: 7
                            StatusDot { status: "busy"; size: 7; anchors.verticalCenter: parent.verticalCenter }
                            Text {
                                text: "Running · " + (view.counts.running || 0) + " active"
                                color: Theme.busy
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                anchors.verticalCenter: parent.verticalCenter
                            }
                        }
                    }
                    Text {
                        visible: text !== ""
                        text: view.spentText
                        color: Theme.textFaint
                        font.pixelSize: 12
                    }
                    Item { Layout.fillWidth: true }
                }
                Text {
                    Layout.fillWidth: true
                    visible: text !== ""
                    text: view.backlog.description || ""
                    color: Theme.textMuted
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
            }
            Btn {
                iconName: "sparkles"
                text: "Propose items"
                variant: "tinted"
                tint: Theme.orch
                tipText: "An AI planner explores the project and adds items"
                onClicked: proposeDialog.openFor(view.backlogId)
            }
            IconBtn {
                boxSize: 32
                iconName: "pencil"
                tip: "Edit backlog"
                onClicked: view.editRequested()
            }
            Btn {
                visible: view.running || view.active > 0
                variant: "secondary"
                iconName: "square"
                text: "Stop"
                tipText: "Stop the " + Fmt.plural(view.active, "agent") + " working on it now — their items go back to to-do "
                         + "and continue in the same sessions when you start again"
                enabled: view.active > 0 || view.running
                onClicked: App.backlogs.stop(view.backlogId)
            }
            Btn {
                variant: view.running ? "secondary" : "primary"
                iconName: view.running ? "pause" : "play"
                text: view.running ? "Pause" : "Start"
                enabled: view.running || (view.counts.todo || 0) > 0
                tipText: view.running ? "Let running items finish; start nothing new"
                       : (view.counts.todo || 0) > 0 ? "Work through the to-do items with the engine, model, effort and parallelism below"
                       : view.proposedCount > 0 ? "Nothing approved yet — approve the proposed items first" : "Nothing to do — add items first"
                onClicked: view.toggleRunning()
            }
        }

        // ---- meta chips ----------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 17
            Layout.rightMargin: 20
            Layout.topMargin: 8
            spacing: 2
            ChipButton {
                iconName: "folder"
                text: Ui.fileName(view.backlog.projectPath || "") || App.shortenPath(view.backlog.projectPath || "")
                tip: App.shortenPath(view.backlog.projectPath || "")
                onClicked: { App.copyToClipboard(view.backlog.projectPath); Store.toast("Path copied", App.shortenPath(view.backlog.projectPath), "", "success") }
            }
            Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 14; color: Theme.border }
            // expert chip
            AbstractButton {
                id: expertChip
                implicitHeight: 26
                implicitWidth: expRow.implicitWidth + 16
                hoverEnabled: true
                onClicked: view.hasExpert ? view.openExpertRequested(view.backlog.expertId) : view.editRequested()
                background: Rectangle {
                    radius: Theme.r2
                    color: expertChip.down ? Theme.pressed : expertChip.hovered ? Theme.hover : "transparent"
                }
                contentItem: Item {
                    Row {
                        id: expRow
                        anchors.centerIn: parent
                        spacing: 7
                        Icon {
                            name: "graduation-cap"
                            size: 14
                            color: view.hasExpert ? "#e879c6" : Theme.textFaint
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Text {
                            width: Math.min(implicitWidth, 220)
                            elide: Text.ElideRight
                            text: view.hasExpert ? view.expert.name : (view.backlog.expertId ? "Missing expert" : "No expert")
                            color: view.hasExpert ? (expertChip.hovered ? Theme.text : Theme.textSecondary)
                                 : view.backlog.expertId ? Theme.warning : Theme.textMuted
                            font.pixelSize: 12
                            font.weight: Font.Medium
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Badge {
                            visible: view.hasExpert && (view.expert.skills || []).length > 0
                            text: (view.expert.skills || []).length
                            iconName: "puzzle"
                            tint: "#e879c6"
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }
                Tip {
                    visible: expertChip.hovered
                    text: view.hasExpert ? "Open expert · " + (view.expert.description || view.expert.name) : "Pick an expert for this backlog"
                }
            }
            Rectangle { Layout.preferredWidth: 1; Layout.preferredHeight: 14; color: Theme.border }
            ChipButton {
                iconName: view.backlog.mode === "single" ? "bot" : "layers"
                text: view.backlog.mode === "single" ? "One long-lived agent" : "Fresh agent per item"
                tip: view.backlog.mode === "single" ? "One agent works through the items in order, keeping its context"
                                                    : "Each item gets a new agent with a clean context"
                onClicked: view.editRequested()
            }
            Rectangle { visible: agentsChip.visible; Layout.preferredWidth: 1; Layout.preferredHeight: 14; color: Theme.border }
            ChipButton {
                id: agentsChip
                visible: view.agents.length > 0
                readonly property int working: view.agents.length - view.finishedAgents.length
                iconName: "bot"
                tint: working > 0 ? Theme.busy : Theme.textMuted
                showChevron: true
                text: Fmt.plural(view.agents.length, "agent") + (working > 0 ? " · " + working + " working" : "")
                tip: "Open one of its agents — finished ones leave the sidebar"
                onClicked: agentsMenu.popup(this, 0, height + 4)
                AppMenu {
                    id: agentsMenu
                    implicitWidth: 300
                    Instantiator {
                        model: view.agents
                        delegate: AppMenuItem {
                            required property var modelData
                            text: modelData.name
                            iconName: modelData.role === "backlog-planner" ? "sparkles" : "bot"
                            hint: Theme.statusLabel(modelData.status)
                                  + (Fmt.valid(modelData.lastActivity) ? " · " + Fmt.ago(modelData.lastActivity) : "")
                                  + (modelData.role === "backlog-planner" ? " · planner" : "")
                            onTriggered: view.openAgentRequested(modelData.id)
                        }
                        onObjectAdded: (i, o) => agentsMenu.insertItem(i, o)
                        onObjectRemoved: (i, o) => agentsMenu.removeItem(o)
                    }
                    AppMenuSeparator {}
                    AppMenuItem {
                        text: "Remove finished agents…"
                        iconName: "trash"
                        danger: true
                        enabled: view.finishedAgents.length > 0
                        onTriggered: Store.removeManyRequested(view.finishedAgents)
                    }
                }
            }
            Item { Layout.fillWidth: true }
        }

        // ---- run settings: what the agents run with (applies to items started from now on) ----------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 20
            Layout.topMargin: 6
            spacing: 8
            Combo {
                Layout.preferredWidth: 130
                model: view.engineChoices
                labelFn: (v) => Theme.engineShort(v)
                hintFn: (v) => Theme.engineName(v)
                tintFn: (v) => Theme.engineColor(v)
                currentIndex: Math.max(0, view.engineChoices.indexOf(view.engine))
                onActivated: (i) => {
                    if (view.engineChoices[i] !== view.engine) view.setRun({ engine: view.engineChoices[i] })
                    currentIndex = Qt.binding(() => Math.max(0, view.engineChoices.indexOf(view.engine)))
                }
            }
            ModelChoice {
                Layout.fillWidth: false
                Layout.preferredWidth: 180
                engine: view.engine
                model: view.backlog.model || ""
                showTier: false
                placeholder: "Default model"
                defaultHint: "Use the engine's default model"
                onCommitted: (m) => { if (m !== (view.backlog.model || "")) view.setRun({ model: m }) }
            }
            Combo {
                Layout.preferredWidth: 120
                model: view.effortChoices
                enabled: view.effortChoices.length > 1
                labelFn: (v) => v !== "" ? v : view.effortChoices.length > 1 ? "Auto effort" : "No effort setting"
                hintFn: (v) => v === "" ? "Use the engine's default effort" : ""
                currentIndex: Math.max(0, view.effortChoices.indexOf(view.backlog.effort || ""))
                onActivated: (i) => {
                    view.setRun({ effort: view.effortChoices[i] })
                    currentIndex = Qt.binding(() => Math.max(0, view.effortChoices.indexOf(view.backlog.effort || "")))
                }
            }
            Text { Layout.leftMargin: 8; text: "In parallel"; color: Theme.textMuted; font.pixelSize: 12 }
            Rectangle {
                id: parallel
                readonly property bool single: view.backlog.mode === "single"
                readonly property int n: single ? 1 : (view.backlog.concurrency || 1)
                implicitWidth: 92
                implicitHeight: 30
                radius: Theme.r2
                color: Theme.surfaceRaised
                border.color: Theme.border
                opacity: single ? 0.45 : 1
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 2
                    spacing: 0
                    IconBtn {
                        boxSize: 26
                        iconName: "minus"
                        enabled: !parallel.single && parallel.n > 1
                        onClicked: view.setRun({ concurrency: parallel.n - 1 })
                    }
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: parallel.n
                        color: Theme.text
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        font.family: Theme.fontMono
                    }
                    IconBtn {
                        boxSize: 26
                        iconName: "plus"
                        enabled: !parallel.single && parallel.n < 8
                        onClicked: view.setRun({ concurrency: parallel.n + 1 })
                    }
                }
                Tip {
                    visible: parallelHov.hovered
                    text: parallel.single ? "One long-lived agent works through the items — change the mode in Edit"
                                          : "At most " + Fmt.plural(parallel.n, "agent") + " working on this backlog at once"
                }
                HoverHandler { id: parallelHov }
            }
            Item { Layout.fillWidth: true }
        }

        // ---- progress ------------------------------------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 20
            Layout.topMargin: 14
            implicitHeight: 64
            radius: Theme.r4
            color: Theme.surface
            border.color: Theme.border
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 16
                anchors.rightMargin: 16
                spacing: 18
                ColumnLayout {
                    spacing: 0
                    Text {
                        text: view.total > 0 ? Math.round(100 * (view.counts.done || 0) / view.total) + "%" : "—"
                        color: Theme.text
                        font.pixelSize: 20
                        font.weight: Font.DemiBold
                        font.family: Theme.fontMono
                    }
                    Text {
                        text: (view.counts.done || 0) + " of " + Fmt.plural(view.total, "item") + " done"
                        color: Theme.textFaint
                        font.pixelSize: 11
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 9
                    BacklogProgress {
                        Layout.fillWidth: true
                        barHeight: 8
                        counts: view.counts
                        total: view.total
                    }
                    Row {
                        spacing: 16
                        Repeater {
                            model: [
                                { label: "done", n: view.counts.done || 0, c: Theme.success },
                                { label: "running", n: view.counts.running || 0, c: Theme.busy },
                                { label: "failed", n: view.counts.failed || 0, c: Theme.danger },
                                { label: "skipped", n: view.counts.skipped || 0, c: Theme.textFaint },
                                { label: "to do", n: view.counts.todo || 0, c: Theme.surfaceActive }
                            ]
                            delegate: Row {
                                required property var modelData
                                spacing: 6
                                opacity: modelData.n > 0 ? 1 : 0.5
                                Rectangle {
                                    width: 7; height: 7; radius: Theme.rad(2)
                                    color: parent.modelData.c
                                    border.color: parent.modelData.label === "to do" ? Theme.borderStrong : "transparent"
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Text {
                                    text: parent.modelData.n + " " + parent.modelData.label
                                    color: Theme.textMuted
                                    font.pixelSize: 12
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                        }
                    }
                }
            }
        }

        // ---- agents' proposals waiting for approval ------------------------------------------------
        Rectangle {
            visible: view.proposedCount > 0
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 20
            Layout.topMargin: 14
            implicitHeight: 44
            radius: Theme.r4
            color: Theme.alpha(Theme.orch, 0.08)
            border.color: Theme.alpha(Theme.orch, 0.3)
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 8
                spacing: 8
                Icon { name: "lightbulb"; size: 15; color: Theme.orch }
                Text {
                    Layout.fillWidth: true
                    text: Fmt.plural(view.proposedCount, "item") + " proposed by agents — " + (view.proposedCount === 1 ? "it doesn't" : "they don't")
                          + " run until you approve"
                    color: Theme.text
                    font.pixelSize: 13
                    elide: Text.ElideRight
                }
                Btn {
                    small: true
                    variant: "ghost"
                    text: view.filter === "proposed" ? "Show all" : "Review"
                    onClicked: view.filter = view.filter === "proposed" ? "all" : "proposed"
                }
                Btn {
                    small: true
                    variant: "ghost"
                    iconName: "x"
                    text: "Reject all"
                    onClicked: {
                        const n = App.backlogs.rejectAll(view.backlogId)
                        Store.toast(Fmt.plural(n, "proposal") + " rejected", "", "", "info")
                    }
                }
                Btn {
                    small: true
                    variant: "primary"
                    iconName: "check"
                    text: "Approve all"
                    onClicked: {
                        const n = App.backlogs.approveAll(view.backlogId)
                        Store.toast(Fmt.plural(n, "item") + " approved", view.running ? "Queued — the backlog is running" : "Queued as to-do — start the backlog to run them", "", "success")
                    }
                }
            }
        }

        // ---- quick add -----------------------------------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 20
            Layout.topMargin: 14
            implicitHeight: addCol.implicitHeight + 12
            radius: Theme.r4
            color: quickField.activeFocus || view.detailsMode ? Theme.fieldFocus : Theme.field
            border.color: quickField.activeFocus || quickDetails.area.activeFocus ? Theme.alpha(Theme.accent, 0.7) : Theme.border
            Behavior on border.color { ColorAnimation { duration: Theme.durFast } }
            ColumnLayout {
                id: addCol
                x: 6
                y: 6
                width: parent.width - 12
                spacing: 6
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    Icon { Layout.leftMargin: 6; name: "plus"; size: 15; color: quickField.activeFocus ? Theme.accent : Theme.textFaint }
                    Field {
                        id: quickField
                        Layout.fillWidth: true
                        flat: true
                        placeholderText: view.detailsMode ? "Item title" : "Add an item — press Enter"
                        Keys.onReturnPressed: view.detailsMode ? quickDetails.area.forceActiveFocus() : view.quickAdd()
                        Keys.onEnterPressed: view.detailsMode ? quickDetails.area.forceActiveFocus() : view.quickAdd()
                        Keys.onEscapePressed: { text = ""; view.detailsMode = false }
                    }
                    Kbd {
                        visible: quickField.text !== "" && !view.detailsMode
                        keys: "Enter"
                    }
                    Btn {
                        small: true
                        variant: view.detailsMode ? "tinted" : "ghost"
                        tint: Theme.accent
                        iconName: "file-text"
                        text: "Add with details"
                        onClicked: {
                            view.detailsMode = !view.detailsMode
                            Qt.callLater(() => quickField.text !== "" && view.detailsMode ? quickDetails.area.forceActiveFocus() : quickField.forceActiveFocus())
                        }
                    }
                }
                ColumnLayout {
                    visible: view.detailsMode
                    Layout.fillWidth: true
                    Layout.leftMargin: 4
                    Layout.rightMargin: 4
                    Layout.bottomMargin: 4
                    spacing: 6
                    AreaField {
                        id: quickDetails
                        Layout.fillWidth: true
                        minHeight: 84
                        maxHeight: 200
                        placeholderText: "Details for the expert: acceptance criteria, references, file paths… (markdown)"
                        onSubmitted: view.quickAdd()
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            Layout.fillWidth: true
                            text: "The expert gets the backlog's description, this title and these details."
                            color: Theme.textFaint
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                        Btn { small: true; variant: "ghost"; text: "Cancel"; onClicked: { view.detailsMode = false; quickDetails.text = "" } }
                        Btn {
                            small: true
                            variant: "primary"
                            text: "Add item"
                            shortcutHint: "Ctrl+Enter"
                            enabled: quickField.text.trim() !== ""
                            onClicked: view.quickAdd()
                        }
                    }
                }
            }
        }

        // ---- filters -------------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 20
            Layout.topMargin: 14
            Layout.bottomMargin: 6
            spacing: 8
            Segmented {
                stretch: false
                segmentHeight: 24
                options: [
                    { value: "all", label: "All  " + view.items.length }
                ].concat(view.proposedCount > 0 || view.filter === "proposed" ? [{ value: "proposed", label: "Proposed  " + view.proposedCount }] : []).concat([
                    { value: "open", label: "Open  " + view.openCount },
                    { value: "done", label: "Done  " + (view.counts.done || 0) },
                    { value: "failed", label: "Failed & skipped  " + ((view.counts.failed || 0) + (view.counts.skipped || 0)) }
                ])
                value: view.filter
                onActivated: (v) => { view.filter = v; value = Qt.binding(() => view.filter) }
            }
            Item { Layout.fillWidth: true }
            Row {
                visible: view.items.length > 1
                spacing: 5
                Icon { name: "grip-vertical"; size: 12; color: Theme.textFaint; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: view.filter === "all" ? "Drag to reorder — the queue runs top to bottom" : "Show all to reorder"
                    color: Theme.textFaint
                    font.pixelSize: 11
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }

        // ---- items ---------------------------------------------------------------------------
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: list
                anchors.fill: parent
                anchors.leftMargin: 18
                anchors.rightMargin: 14
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: AppScrollBar {}
                bottomMargin: 20
                spacing: 2
                displaced: Transition { NumberAnimation { properties: "y"; duration: Theme.dur; easing.type: Easing.OutCubic } }
                model: DelegateModel {
                    id: dm
                    model: view.shown
                    delegate: DropArea {
                        id: slot
                        required property var modelData
                        required property int index
                        readonly property int visualIndex: DelegateModel.itemsIndex
                        width: list.width - 6
                        height: rowItem.implicitHeight
                        onEntered: (drag) => {
                            const from = drag.source.visualIndex
                            if (from !== undefined && from !== slot.visualIndex) dm.items.move(from, slot.visualIndex)
                        }
                        BacklogItemRow {
                            id: rowItem
                            readonly property int visualIndex: slot.visualIndex
                            width: slot.width
                            item: slot.modelData
                            number: view.filter === "all" ? slot.visualIndex + 1 : (view.indexOf[slot.modelData.id] || 0) + 1
                            count: view.items.length
                            expanded: view.isExpanded(slot.modelData.id)
                            draggable: view.filter === "all" && view.items.length > 1
                            Drag.active: rowItem.dragging
                            Drag.source: rowItem
                            Drag.hotSpot.x: 24
                            Drag.hotSpot.y: 20
                            states: State {
                                when: rowItem.dragging
                                ParentChange { target: rowItem; parent: list }
                                PropertyChanges { rowItem.z: 10 }
                            }
                            onToggleRequested: view.toggle(slot.modelData.id)
                            onAction: (name) => view.act(slot.modelData, name)
                            onSaveRequested: (t, d) => App.backlogs.updateItem(view.backlogId, slot.modelData.id, { title: t, details: d })
                            onDragFinished: Qt.callLater(() => view.move(rowItem.item.id, rowItem.visualIndex))
                        }
                    }
                }
            }

            // empty states
            ColumnLayout {
                visible: view.items.length === 0
                anchors.horizontalCenter: parent.horizontalCenter
                y: Math.max(20, parent.height * 0.18)
                width: Math.min(420, parent.width - 48)
                spacing: 8
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 40
                    Layout.preferredHeight: 40
                    radius: Theme.rad(11)
                    color: Theme.surfaceRaised
                    border.color: Theme.border
                    Icon { anchors.centerIn: parent; name: "list-todo"; size: 18; color: Theme.textMuted }
                }
                Text {
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    horizontalAlignment: Text.AlignHCenter
                    text: "Nothing queued yet"
                    color: Theme.textSecondary
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: "Add items above, or let an AI planner read the project and propose a list. Any agent can propose items too — they wait here for your approval."
                    color: Theme.textFaint
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                Btn {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 6
                    variant: "tinted"
                    tint: Theme.orch
                    iconName: "sparkles"
                    text: "Propose items with AI"
                    onClicked: proposeDialog.openFor(view.backlogId)
                }
            }
            Text {
                visible: view.items.length > 0 && view.shown.length === 0
                anchors.horizontalCenter: parent.horizontalCenter
                y: 40
                text: view.filter === "proposed" ? "No proposals waiting."
                    : view.filter === "open" ? "Nothing open — every item is done, failed or skipped."
                    : view.filter === "done" ? "No finished items yet."
                    : "No failed or skipped items."
                color: Theme.textFaint
                font.pixelSize: 12
            }
        }
    }
}
