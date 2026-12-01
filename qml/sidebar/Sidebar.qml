import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

Rectangle {
    id: sb
    color: Theme.sideBg

    AgentContextMenu { id: ctxMenu }

    Connections {
        target: Store
        function onProjectSwitcherRequested() { switcher.openPopup() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // The whole bar scrolls as one column; the footer below stays pinned.
        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            contentHeight: col.height
            ScrollBar.vertical: AppScrollBar {}

            ColumnLayout {
                id: col
                width: flick.width
                // fill the viewport when there is room, so the terminals sit at the bottom
                height: Math.max(flick.height, implicitHeight)
                spacing: 0

                // ---- brand -----------------------------------------------------------
                RowLayout {
                    visible: !Theme.framed
                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 10
                    Layout.topMargin: 14
                    Layout.preferredHeight: 30
                    spacing: 10
                    Rectangle {
                        Layout.preferredWidth: 24
                        Layout.preferredHeight: 24
                        radius: Theme.rad(7)
                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0; color: Theme.orchA }
                            GradientStop { position: 1; color: Theme.orchB }
                        }
                        Icon { anchors.centerIn: parent; name: "glyph-orch"; size: 15; color: "#ffffff" }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: "Orchestrator"
                        color: Theme.text
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                        font.letterSpacing: -0.1
                    }
                    IconBtn {
                        iconName: "search"
                        tip: "Command palette"
                        shortcut: "Ctrl+K"
                        onClicked: Store.paletteRequested()
                    }
                }

                // ---- project switcher --------------------------------------------------
                ProjectSwitcher {
                    id: switcher
                    Layout.fillWidth: true
                    Layout.leftMargin: 10
                    Layout.rightMargin: 8
                    Layout.topMargin: 12
                }

                // ---- primary actions -------------------------------------------------
                Btn {
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    Layout.topMargin: 10
                    variant: "primary"
                    iconName: "plus"
                    text: "New agent"
                    shortcutHint: "Ctrl+N"
                    onClicked: Store.requestNewAgent()
                }

                ResumeBanner {
                    visible: shown && Store.view !== "mission" // Mission Control shows its own
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    Layout.topMargin: 10
                    compact: true
                }

                ColumnLayout {
                    Layout.fillHeight: false
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    Layout.rightMargin: 8
                    Layout.topMargin: 10
                    spacing: 1
                    NavItem {
                        Layout.fillWidth: true
                        iconName: "layout-grid"
                        text: "Mission Control"
                        active: Store.view === "mission"
                        badge: Store.pendingPermissionsTotal + App.comms.openQuestions + Store.pendingSpawnsTotal
                        shortcut: "Ctrl+M"
                        onClicked: Store.openMission()
                    }
                    NavItem {
                        Layout.fillWidth: true
                        iconName: "target"
                        text: "Goals"
                        active: Store.view === "goals"
                        badge: App.goals.goals.filter(g => g.status === "paused").length
                        onClicked: Store.openGoals()
                    }
                    NavItem {
                        Layout.fillWidth: true
                        iconName: "list-todo"
                        text: "Backlogs"
                        active: Store.view === "backlogs"
                        badge: App.backlogs.backlogs.filter(b => b.running).length
                        badgeTint: Theme.busy
                        onClicked: Store.openBacklogs()
                    }

                    NavItem {
                        Layout.fillWidth: true
                        iconName: "search"
                        text: "Search chats"
                        active: Store.view === "searchchats"
                        shortcut: "Ctrl+Shift+F"
                        onClicked: Store.openSearchChats()
                    }

                    // Library: reference pages, collapsible (the active page stays visible)
                    MouseArea {
                        id: libHead
                        readonly property bool open: Store.isCollapsed("nav:library-open")   // closed by default
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        Layout.topMargin: 2
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: Store.toggleCollapsed("nav:library-open")
                        Icon {
                            id: libChev
                            x: 12
                            anchors.verticalCenter: parent.verticalCenter
                            name: "chevron-right"
                            size: 12
                            color: libHead.containsMouse ? Theme.textSecondary : Theme.textFaint
                            rotation: libHead.open ? 90 : 0
                            Behavior on rotation { NumberAnimation { duration: Theme.dur } }
                        }
                        Text {
                            anchors.left: libChev.right
                            anchors.leftMargin: 8
                            anchors.verticalCenter: parent.verticalCenter
                            text: "LIBRARY"
                            color: libHead.containsMouse ? Theme.textMuted : Theme.textFaint
                            font.pixelSize: 10
                            font.weight: Font.DemiBold
                            font.letterSpacing: 0.9
                        }
                        Text {
                            visible: !libHead.open
                            anchors.right: parent.right
                            anchors.rightMargin: 10
                            anchors.verticalCenter: parent.verticalCenter
                            text: "Workflows · Experts · Products · Screenshots · Code map · Cost"
                            color: Theme.textDisabled
                            font.pixelSize: 10
                            elide: Text.ElideRight
                            width: Math.min(implicitWidth, parent.width - 110)
                        }
                    }
                    Repeater {
                        model: [
                            { view: "workflows", icon: "workflow", text: "Workflows", shortcut: "Ctrl+Shift+W" },
                            { view: "experts", icon: "graduation-cap", text: "Experts", shortcut: "" },
                            { view: "products", icon: "blocks", text: "Products", shortcut: "" },
                            { view: "screenshots", icon: "images", text: "Screenshots", shortcut: "" },
                            { view: "codemap", icon: "code-graph", text: "Code map", shortcut: "" },
                            { view: "cost", icon: "coins", text: "Cost", shortcut: "" },
                            { view: "grab", icon: "hand", text: "Grab session", shortcut: "Ctrl+G" }
                        ]
                        delegate: NavItem {
                            required property var modelData
                            readonly property bool shown: libHead.open || Store.view === modelData.view
                            Layout.fillWidth: true
                            Layout.preferredHeight: shown ? 32 : 0
                            visible: shown
                            iconName: modelData.icon
                            text: modelData.text
                            shortcut: modelData.shortcut
                            active: Store.view === modelData.view
                            badge: modelData.view === "grab" ? App.scanner.liveSessions.length : 0
                            badgeTint: Theme.textMuted
                            onClicked: {
                                switch (modelData.view) {
                                case "workflows": Store.openWorkflows(); break
                                case "experts": Store.openExperts(); break
                                case "products": Store.openProducts(); break
                                case "screenshots": Store.openScreenshots(); break
                                case "codemap": Store.openCodeMap(Store.currentProject); break
                                case "cost": Store.openCost(); break
                                case "grab": Store.grabRequested(); break
                                }
                            }
                        }
                    }
                }

                // ---- agents (current project) / projects (all) --------------------------
                SectionHeader {
                    Layout.fillWidth: true
                    Layout.leftMargin: 18
                    Layout.rightMargin: 10
                    Layout.topMargin: 16
                    Layout.bottomMargin: 2
                    text: Store.allProjects ? "Projects" : "Agents"
                    detail: Store.allProjects ? (Store.projects.length > 0 ? String(Store.projects.length) : "")
                                              : (Store.visibleAgents.length > 0 ? String(Store.visibleAgents.length) : "")
                    IconBtn {
                        visible: !Store.allProjects && Store.currentProject !== ""
                        boxSize: 22
                        iconSize: 14
                        iconName: "layout-grid"
                        tip: "Project overview"
                        onClicked: Store.openProject(Store.currentProject)
                    }
                    IconBtn {
                        visible: Store.stoppedAgents.length > 0
                        boxSize: 22
                        iconSize: 14
                        iconName: "trash"
                        tip: "Clear " + Fmt.plural(Store.stoppedAgents.length, "stopped agent")
                        onClicked: Store.removeStoppedAgents()
                    }
                    IconBtn {
                        visible: Store.visibleAgents.length > 1
                        boxSize: 22
                        iconSize: 14
                        iconName: Store.agentSelectMode ? "x" : "list-checks"
                        tip: Store.agentSelectMode ? "Cancel selection" : "Select agents to remove"
                        onClicked: Store.setAgentSelectMode(!Store.agentSelectMode)
                    }
                    IconBtn {
                        boxSize: 22
                        iconSize: 14
                        iconName: "plus"
                        tip: Store.allProjects || Store.currentProject === "" ? "New agent" : "New agent in " + Store.currentProjectName
                        shortcut: "Ctrl+N"
                        onClicked: Store.requestNewAgent()
                    }
                }

                ListView {
                    id: tree
                    Layout.fillWidth: true
                    Layout.preferredHeight: contentHeight // the bar scrolls, not the list
                    interactive: false
                    clip: true
                    // Single project: its agents (orchestrator → workers). All projects: a
                    // header per project followed by its agents. Either way backlog agents
                    // still working come last, under their own collapsible header.
                    model: {
                        const rows = []
                        const addAgents = (g, path) => {
                            for (const e of g.agents)
                                if (!e.backlog) rows.push({ type: "agent", agent: e.agent, depth: e.depth, path: path, backlog: false })
                            const bl = Store.sidebarBacklogEntries(g)
                            if (bl.length === 0) return
                            rows.push({ type: "backlogs", agents: bl.map(e => e.agent), path: path })
                            for (const e of bl) rows.push({ type: "agent", agent: e.agent, depth: e.depth, path: path, backlog: true })
                        }
                        if (!Store.allProjects) {
                            if (Store.currentGroup) addAgents(Store.currentGroup, "")
                            return rows
                        }
                        for (const g of Store.projects) {
                            rows.push({ type: "project", path: g.path })
                            addAgents(g, g.path)
                        }
                        return rows
                    }
                    delegate: Item {
                        id: slot
                        required property var modelData
                        required property int index
                        width: tree.width
                        height: loader.status === Loader.Ready ? loader.height + (slot.modelData.type === "project" && slot.index > 0 ? 6 : 0) : 0
                        Loader {
                            id: loader
                            y: slot.modelData.type === "project" && slot.index > 0 ? 6 : 0
                            width: parent.width
                            sourceComponent: slot.modelData.type === "project" ? projC : slot.modelData.type === "backlogs" ? backlogsC : agentC
                            Component {
                                id: projC
                                ProjectGroupHeader {
                                    project: Store.workspaceProject(slot.modelData.path) || ({ path: slot.modelData.path, name: Store.projectName(slot.modelData.path) })
                                    onNewAgentRequested: (p) => Store.requestNewAgent(p)
                                    onEditContextRequested: (p) => Store.projectContextRequested(p)
                                    onWorkflowBuilderRequested: (p) => Store.draftWorkflow(p)
                                    onOverviewRequested: (p) => Store.openProject(p)
                                }
                            }
                            Component {
                                id: backlogsC
                                BacklogSectionHeader {
                                    agents: slot.modelData.agents
                                    projectPath: slot.modelData.path
                                    baseIndent: Store.allProjects ? 18 : 0
                                }
                            }
                            Component {
                                id: agentC
                                AgentRow {
                                    agent: slot.modelData.agent
                                    depth: slot.modelData.depth
                                    projectPath: slot.modelData.path
                                    inBacklogSection: slot.modelData.backlog
                                    baseIndent: Store.allProjects ? 18 : 0
                                    onContextMenuRequested: (a) => { ctxMenu.agent = a; ctxMenu.popup() }
                                }
                            }
                        }
                    }
                }

                // empty states
                Column {
                    visible: tree.count === 0
                    Layout.fillWidth: true
                    Layout.leftMargin: 18
                    Layout.rightMargin: 18
                    Layout.topMargin: 10
                    spacing: 6
                    Text {
                        text: Store.projects.length === 0 || Store.currentProject === "" ? "No agents yet"
                              : "No agents in " + Store.currentProjectName
                        color: Theme.textSecondary
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }
                    Text {
                        width: parent.width
                        text: Store.projects.length === 0 || Store.currentProject === ""
                              ? "Start a Claude Code or Command Code agent in a project folder, or grab a session that's already running in a terminal."
                              : "Start an agent here, or switch project with Ctrl+P."
                        color: Theme.textFaint
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        lineHeight: 1.25
                    }
                    Row {
                        visible: Store.currentProject !== "" && !Store.allProjects
                        topPadding: 4
                        spacing: 6
                        Btn { small: true; iconName: "plus"; text: "New agent here"; onClicked: Store.requestNewAgent(Store.currentProject) }
                        Btn { small: true; variant: "ghost"; text: "Overview"; onClicked: Store.openProject(Store.currentProject) }
                    }
                }

                // keep the terminals just above the footer when the content is short
                Item { Layout.fillHeight: true }

                // ---- terminals ----------------------------------------------------------
                SectionHeader {
                    Layout.fillWidth: true
                    Layout.leftMargin: 18
                    Layout.rightMargin: 10
                    Layout.topMargin: 6
                    Layout.bottomMargin: 2
                    text: "Terminals"
                    detail: Store.terminals.count > 0 ? String(Store.terminals.count) : ""
                    IconBtn {
                        boxSize: 22
                        iconSize: 14
                        iconName: "plus"
                        tip: "New shell"
                        shortcut: "Ctrl+T"
                        onClicked: Store.openShell()
                    }
                }
                ColumnLayout {
                    Layout.fillHeight: false
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    Layout.rightMargin: 8
                    spacing: 1
                    Repeater {
                        model: Store.terminals
                        delegate: NavItem {
                            id: tn
                            required property string tid
                            required property string title
                            required property bool running
                            required property string kind
                            Layout.fillWidth: true
                            iconName: kind === "agent" ? "terminal" : "square-terminal"
                            text: title
                            iconTint: running ? (active ? Theme.text : Theme.textMuted) : Theme.textFaint
                            active: Store.view === "terminal" && Store.currentTerminal === tid
                            onClicked: Store.showTerminal(tid)
                            IconBtn {
                                anchors.right: parent.right
                                anchors.rightMargin: 4
                                anchors.verticalCenter: parent.verticalCenter
                                visible: tn.containsMouse || hovered
                                boxSize: 22
                                iconSize: 13
                                iconName: "x"
                                tip: "Close terminal"
                                onClicked: Store.closeTerminal(tn.tid)
                            }
                        }
                    }
                }
            }
        }

        // selection bar: shown while picking agents to remove
        RowLayout {
            visible: Store.agentSelectMode
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.topMargin: 6
            Layout.bottomMargin: 2
            spacing: 6
            Btn {
                small: true
                variant: "ghost"
                readonly property bool all: Store.visibleAgents.length > 0 && Store.selectedAgentIds.length === Store.visibleAgents.length
                text: all ? "Clear" : "Select all"
                onClicked: Store.selectedAgentIds = all ? [] : Store.visibleAgents.map(a => a.id)
            }
            Text {
                Layout.fillWidth: true
                text: Store.selectedAgentIds.length + " selected"
                color: Theme.textFaint
                font.pixelSize: 12
                elide: Text.ElideRight
            }
            Btn {
                small: true
                variant: "danger"
                iconName: "trash"
                text: "Remove"
                enabled: Store.selectedAgentIds.length > 0
                onClicked: Store.removeSelectedAgents()
            }
        }

        // other projects that need the user
        MouseArea {
            id: otherLine
            readonly property var list: Store.otherProjectsNeedingYou
            visible: !Store.allProjects && list.length > 0
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 4
            Layout.preferredHeight: visible ? 34 : 0
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: Store.jumpToAttention()
            Rectangle {
                anchors.fill: parent
                radius: Theme.r3
                color: Theme.alpha(Theme.warning, otherLine.containsMouse ? 0.12 : 0.07)
                border.color: Theme.alpha(Theme.warning, 0.3)
            }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                spacing: 8
                Icon { name: "shield-alert"; size: 14; color: Theme.warning }
                Text {
                    Layout.fillWidth: true
                    text: otherLine.list.length === 1
                          ? otherLine.list[0].name + " needs you"
                          : otherLine.list.length + " other projects need you"
                    color: Theme.warning
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    elide: Text.ElideRight
                }
                Icon { name: "arrow-right"; size: 13; color: Theme.warning }
            }
            Tip {
                visible: otherLine.containsMouse
                text: otherLine.list.map(g => g.name + " (" + (Store.attention[g.path] || 0) + ")").join(", ")
            }
        }

        // ---- footer ---------------------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.topMargin: 8
            Layout.preferredHeight: 1
            color: Theme.border
        }
        HelperEntry {
            Layout.fillWidth: true
            Layout.leftMargin: 8
            Layout.rightMargin: 8
            Layout.topMargin: 8
        }
        ColumnLayout {
            Layout.fillHeight: false
            Layout.fillWidth: true
            Layout.leftMargin: 16
            Layout.rightMargin: 10
            Layout.topMargin: 10
            Layout.bottomMargin: 10
            spacing: 6

            Repeater {
                model: [
                    { engine: "claude", ok: App.claudeAvailable, version: App.claudeVersion },
                    { engine: "cmd", ok: App.cmdAvailable, version: App.cmdVersion },
                    { engine: "cursor", ok: App.cursorAvailable, version: App.cursorVersion },
                    { engine: "codex", ok: App.codexAvailable, version: App.codexVersion },
                    { engine: "opencode", ok: App.opencodeAvailable, version: App.opencodeVersion }
                ].concat(App.ollamaAvailable ? [{ engine: "ollama", ok: true, version: "" }] : [])
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: Theme.rad(3)
                        color: modelData.ok ? Theme.engineColor(modelData.engine) : "transparent"
                        border.color: modelData.ok ? "transparent" : Theme.textFaint
                    }
                    Text {
                        Layout.fillWidth: true
                        text: Theme.engineName(modelData.engine)
                        color: modelData.ok ? Theme.textSecondary : Theme.textFaint
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    Text {
                        text: modelData.ok ? (modelData.version ? "v" + modelData.version : "found") : "not installed"
                        color: Theme.textFaint
                        font.pixelSize: 11
                        font.family: modelData.ok && modelData.version ? Theme.fontMono : Theme.fontSans
                    }
                }
            }

            // Claude subscription windows (appear once a Claude session has run), with
            // the usage forecast: status chip, projected usage at reset (ghost), popover;
            // plus Command Code and Cursor Agent plan usage once read.
            MouseArea {
                id: usage
                readonly property var u: App.claudeUsage || ({})
                readonly property var fc: Store.forecast || ({})
                readonly property var cu: App.cmdUsage ? (App.cmdUsage.usage || ({})) : ({})
                readonly property var xu: App.cursorUsage ? (App.cursorUsage.usage || ({})) : ({})
                readonly property bool hasClaude: u.fiveHour !== undefined || u.sevenDay !== undefined
                readonly property bool hasCmd: cu.usedPercent !== undefined
                readonly property bool hasCursor: xu.autoPercent !== undefined || xu.apiPercent !== undefined
                visible: hasClaude || hasCmd || hasCursor
                Layout.fillWidth: true
                Layout.topMargin: 4
                Layout.leftMargin: -6
                Layout.rightMargin: -2
                implicitHeight: usageCol.implicitHeight + 8
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: usagePop.opened ? usagePop.close() : usagePop.open()
                function resetText(d) {
                    if (!Fmt.valid(d)) return ""
                    const dt = new Date(d)
                    const hours = (dt.getTime() - Fmt.now.getTime()) / 3600000
                    return hours > 20 ? Qt.formatDateTime(dt, "ddd HH:mm") : Qt.formatTime(dt, "HH:mm")
                }
                function renewDays(d) {
                    if (!Fmt.valid(d)) return ""
                    const days = Math.round((new Date(d).getTime() - Fmt.now.getTime()) / 86400000)
                    return days > 0 ? days + "d" : ""
                }
                Connections {
                    target: Store
                    function onUsagePopoverRequested() { usagePop.open() }
                }
                UsagePopover {
                    id: usagePop
                    x: 0
                    y: -height - 8
                }
                Rectangle {
                    anchors.fill: parent
                    radius: Theme.r2
                    color: usage.containsMouse || usagePop.opened ? Theme.hover : "transparent"
                }
                ColumnLayout {
                    id: usageCol
                    x: 6
                    y: 4
                    width: parent.width - 8
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            Layout.fillWidth: true
                            text: usage.hasClaude ? "Claude usage" : "Usage"
                            color: Theme.textFaint
                            font.pixelSize: 11
                        }
                        UsageChip {
                            visible: usage.hasClaude
                            status: usage.fc.status || "unknown"
                            implicitHeight: 16
                            pixelSize: 9
                        }
                    }
                    Repeater {
                        model: [
                            { label: "5h", key: "fiveHour", value: usage.u.fiveHour, resets: usage.u.fiveHourResetsAt },
                            { label: "7d", key: "sevenDay", value: usage.u.sevenDay, resets: usage.u.sevenDayResetsAt }
                        ].filter(x => x.value !== undefined && x.value !== null)
                        delegate: RowLayout {
                            id: usageRow
                            required property var modelData
                            readonly property real f: Math.max(0, Math.min(1, Number(modelData.value) || 0))
                            readonly property var w: usage.fc[modelData.key] || ({})
                            readonly property real proj: w.projected !== undefined ? Math.max(f, Math.min(1, Number(w.projected) || 0)) : f
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                Layout.preferredWidth: 16
                                text: usageRow.modelData.label
                                color: Theme.textFaint
                                font.pixelSize: 11
                                font.family: Theme.fontMono
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 4
                                radius: Theme.rad(2)
                                color: Theme.surfaceActive
                                Rectangle {
                                    // projected at reset
                                    width: Math.max(3, parent.width * usageRow.proj)
                                    height: parent.height
                                    radius: Theme.rad(2)
                                    color: Theme.alpha(Store.usageColor(usageRow.w.status || "unknown"), 0.35)
                                }
                                Rectangle {
                                    width: Math.max(3, parent.width * usageRow.f)
                                    height: parent.height
                                    radius: Theme.rad(2)
                                    color: usageRow.f > 0.9 ? Theme.danger : usageRow.f > 0.7 ? Theme.warning : Theme.cc
                                }
                            }
                            Text {
                                text: Math.round(usageRow.f * 100) + "%" + (usage.resetText(usageRow.modelData.resets) ? " · " + usage.resetText(usageRow.modelData.resets) : "")
                                color: Theme.textFaint
                                font.pixelSize: 11
                            }
                        }
                    }
                    Text {
                        // Claude's 5-hour limit / lower priority (details and the switch in the popover)
                        visible: App.claudeLowPriority || App.claudeUsage.sessionLimited === true
                        Layout.fillWidth: true
                        text: App.claudeLowPriority ? "Lower priority until " + Fmt.time(App.claudeLowPriorityUntil)
                                                    : "5-hour limit reached · click for options"
                        color: App.claudeLowPriority ? Theme.accent : Theme.warning
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                    RowLayout {
                        visible: usage.hasCmd
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            Layout.preferredWidth: 16
                            text: "cmd"
                            color: Theme.textFaint
                            font.pixelSize: 9
                            font.family: Theme.fontMono
                        }
                        Rectangle {
                            readonly property real f: Math.max(0, Math.min(1, (Number(usage.cu.usedPercent) || 0) / 100))
                            Layout.fillWidth: true
                            implicitHeight: 4
                            radius: Theme.rad(2)
                            color: Theme.surfaceActive
                            Rectangle {
                                width: Math.max(3, parent.width * parent.f)
                                height: parent.height
                                radius: Theme.rad(2)
                                color: parent.f > 0.9 ? Theme.danger : parent.f > 0.7 ? Theme.warning : Theme.cmd
                            }
                        }
                        Text {
                            text: Math.round(Number(usage.cu.usedPercent) || 0) + "%" + (usage.cu.daysToRenew !== undefined ? " · " + usage.cu.daysToRenew + "d" : "")
                            color: Theme.textFaint
                            font.pixelSize: 11
                        }
                    }
                    // Cursor meters its monthly allowance in two pools: its own models (Auto, Composer) and all others
                    Repeater {
                        model: !usage.hasCursor ? [] : [
                            { label: "cur", percent: usage.xu.autoPercent, days: usage.renewDays(usage.xu.resetsAt) },
                            { label: "oth", percent: usage.xu.apiPercent, days: "" }
                        ].filter(x => x.percent !== undefined)
                        delegate: RowLayout {
                            id: curRow
                            required property var modelData
                            readonly property real f: Math.max(0, Math.min(1, (Number(modelData.percent) || 0) / 100))
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                Layout.preferredWidth: 16
                                text: curRow.modelData.label
                                color: Theme.textFaint
                                font.pixelSize: 9
                                font.family: Theme.fontMono
                            }
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 4
                                radius: Theme.rad(2)
                                color: Theme.surfaceActive
                                Rectangle {
                                    width: Math.max(3, parent.width * curRow.f)
                                    height: parent.height
                                    radius: Theme.rad(2)
                                    color: curRow.f > 0.9 ? Theme.danger : curRow.f > 0.7 ? Theme.warning : Theme.cursor
                                }
                            }
                            Text {
                                text: Math.round(curRow.f * 100) + "%" + (curRow.modelData.days ? " · " + curRow.modelData.days : "")
                                color: Theme.textFaint
                                font.pixelSize: 11
                            }
                        }
                    }
                }
                Tip {
                    visible: usage.containsMouse && !usagePop.opened && (usage.fc.message || "") !== ""
                    text: usage.fc.message || ""
                }
            }

            // Claude in boxes: the account or the API key, when both are there (Settings → Logins has the details).
            RowLayout {
                id: boxAuth
                readonly property var bx: App.boxes
                visible: !!bx && bx.enabled && bx.hasClaudeAccount && bx.hasClaudeKey
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    text: "Claude in boxes"
                    color: Theme.textFaint
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
                Segmented {
                    stretch: false
                    segmentHeight: 18
                    options: [{ value: "account", label: "Account" }, { value: "apikey", label: "API key" }]
                    value: boxAuth.bx ? boxAuth.bx.claudeAuth : ""
                    onActivated: (v) => App.setSetting("boxes/claudeAuth", v)
                }
            }

            // "Power off when finished" is armed: what it's waiting for (click for details / cancel).
            MouseArea {
                id: powerStrip
                visible: App.power.armed
                Layout.fillWidth: true
                Layout.topMargin: 6
                implicitHeight: 30
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: powerPop.opened ? powerPop.close() : powerPop.open()
                Rectangle {
                    anchors.fill: parent
                    radius: Theme.r2
                    color: Theme.alpha(Theme.warning, powerStrip.containsMouse ? 0.14 : 0.08)
                    border.color: Theme.alpha(Theme.warning, 0.35)
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 6
                    Icon { name: "power"; size: 13; color: Theme.warning }
                    Text {
                        Layout.fillWidth: true
                        readonly property int n: (App.power.blockers || []).filter(b => !(App.power.ignoreWaiting && b.kind === "waiting")).length
                        text: App.power.phase === "countdown" ? "Powering off in " + App.power.secondsLeft + " s"
                              : App.power.phase === "settling" ? "All finished — about to start the countdown"
                              : (App.power.action === "poweroff" ? "Power off" : App.power.action === "hibernate" ? "Hibernate"
                                 : App.power.action === "suspend" ? "Suspend" : "Quit") + " when done · " + n + " left"
                        color: Theme.text
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }
            }

            RowLayout {
                id: footerRow
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 12
                // anchored to the footer row (left-aligned like the usage popover; wider than the sidebar)
                PowerPopover {
                    id: powerPop
                    x: -6
                    y: -height - 8
                }
                Connections {
                    target: Store
                    function onPowerPopoverRequested() { powerPop.open() }
                }
                Row {
                    spacing: 5
                    StatusDot { status: App.busyCount > 0 ? "busy" : "stopped"; size: 6; anchors.verticalCenter: parent.verticalCenter }
                    Text { text: App.busyCount + " busy"; color: Theme.textMuted; font.pixelSize: 12 }
                }
                Row {
                    spacing: 5
                    StatusDot { status: App.waitingCount > 0 ? "waiting" : "stopped"; size: 6; anchors.verticalCenter: parent.verticalCenter }
                    Text { text: App.waitingCount + " waiting"; color: App.waitingCount > 0 ? Theme.warning : Theme.textMuted; font.pixelSize: 12 }
                }
                Text {
                    Layout.fillWidth: true
                    text: Fmt.cost(App.totalCostUsd)
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    font.family: Theme.fontMono
                    horizontalAlignment: Text.AlignRight
                }
                IconBtn {
                    id: powerBtn
                    boxSize: 26
                    iconName: "power"
                    active: App.power.armed
                    iconColor: App.power.armed ? Theme.warning : hovered ? Theme.text : Theme.textMuted
                    tip: App.power.armed ? "Power off when finished — armed" : "Power off when finished…"
                    onClicked: powerPop.opened ? powerPop.close() : powerPop.open()
                }
                IconBtn {
                    boxSize: 26
                    iconName: "settings"
                    tip: "Settings"
                    shortcut: "Ctrl+,"
                    onClicked: Store.settingsRequested()
                }
            }
        }
    }
}
