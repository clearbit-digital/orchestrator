import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Dashboard: totals, what needs the human, every agent at a glance, global comms.
Rectangle {
    id: mc
    color: Theme.paneBg

    // The page stays alive after its first visit, and App.agents changes with every streamed token of every
    // agent. Recomputing on each change (every agent, every comms message) kept the window busy, and the backlog
    // that piles up while the Mac sleeps froze it on wake. A change only marks the page stale: it recomputes at
    // most every 250 ms while shown, and once when it is shown again.
    property int rev: 0
    property bool stale: false
    function touch() {
        stale = true
        if (visible && !refreshTimer.running)
            refreshTimer.start()
    }
    function refresh() {
        if (!stale || !visible)
            return
        stale = false
        rev++
    }
    onVisibleChanged: refresh()
    Timer { id: refreshTimer; interval: 250; onTriggered: mc.refresh() }
    Connections { target: App; function onCountsChanged() { mc.touch() } }
    Connections {
        target: App.agents
        function onCountChanged() { mc.touch() }
        function onDataChanged() { mc.touch() }
        function onModelReset() { mc.touch() }
    }
    Connections {
        target: App.comms
        function onCountChanged() { mc.touch() }
        function onDataChanged() { mc.touch() }
    }

    readonly property var agentsList: {
        rev
        const out = []
        for (let i = 0; i < App.agents.count; ++i) out.push(App.agents.at(i))
        return out
    }
    // A backlog agent that finished its item is out of the sidebar (Store.projects hidden) —
    // Mission Control follows the sidebar; its backlog brings it back when there is work.
    readonly property var listedAgents: {
        const hidden = {}
        for (const g of Store.projects)
            for (const e of g.agents)
                if (e.hidden) hidden[e.agent.id] = true
        return agentsList.filter(a => !hidden[a.id])
    }
    readonly property var listedIds: {
        const ids = {}
        for (const a of listedAgents) ids[a.id] = true
        return ids
    }
    // Open questions, but only while both ends are still in the sidebar: a question from (or to) an
    // agent that was removed or went back into its backlog is not waiting on you any more.
    readonly property var openQuestions: {
        rev
        if (App.comms.openQuestions === 0)
            return [] // the usual case: no need to turn every message into a JS object
        const out = []
        for (let i = 0; i < App.comms.count; ++i) {
            const m = App.comms.get(i)
            if (m.kind !== "question" || m.state !== "pending") continue
            if (m.fromId !== "user" && !listedIds[m.fromId]) continue
            if (m.toId !== "user" && !listedIds[m.toId]) continue
            out.push({ type: "question", msgId: m.msgId, fromName: m.fromName, toName: m.toName, text: m.text })
        }
        return out
    }
    readonly property int orchestrators: listedAgents.filter(a => a.role === "orchestrator").length
    readonly property int workers: listedAgents.filter(a => a.role === "worker").length
    readonly property real totalTokens: agentsList.reduce((s, a) => s + a.inputTokens + a.outputTokens, 0)

    readonly property var attention: {
        rev
        const out = []
        for (const a of listedAgents) {
            for (const p of (a.pendingPermissionList || [])) {
                const type = p.toolKind === "approval" ? "approval"
                           : p.toolName === "ExitPlanMode" ? "plan" : p.toolName === "AskUserQuestion" ? "ask" : "permission"
                const d = p.toolDetail || {}
                let summary = p.toolSummary || ""
                if (type === "plan" && d.plan) summary = String(d.plan).replace(/^#+\s*/gm, "").split("\n").filter(l => l.trim() !== "")[0] || summary
                out.push({ type: type, agent: a, agentName: a.name, requestId: p.requestId, toolName: p.toolName,
                           toolKind: p.toolKind, summary: summary, title: p.toolSummary || "", text: p.text || "",
                           detail: p.toolDetail || ({}) })
            }
        }
        return out.concat(openQuestions)
    }

    AgentContextMenu { id: ctxMenu }

    // Project filter chip: everything (default) or just the sidebar's current project.
    property bool onlyCurrent: false
    readonly property var projectGroups: {
        const out = []
        for (const g of Store.projects) {
            const agents = g.agents.filter(e => !e.hidden)
            if (agents.length === 0 || (onlyCurrent && g.path !== Store.currentProject)) continue
            out.push({ path: g.path, name: g.name, pinned: g.pinned, agents: agents })
        }
        return out
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentHeight: page.implicitHeight + 56
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}

            ColumnLayout {
                id: page
                x: 32
                y: 28
                width: flick.width - 64
                spacing: 24

                // ---- header ------------------------------------------------------
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            Layout.fillWidth: true
                            text: "Mission Control"
                            color: Theme.text
                            font.pixelSize: 22
                            font.weight: Font.DemiBold
                            font.letterSpacing: -0.4
                        }
                        Text {
                            text: mc.listedAgents.length === 0 ? "Nothing running yet."
                                  : Fmt.plural(mc.listedAgents.length, "agent") + " · " + App.busyCount + " working · "
                                    + (App.waitingCount + mc.openQuestions.length) + " waiting on you"
                            color: Theme.textMuted
                            font.pixelSize: 13
                        }
                    }
                    Btn { iconName: "coins"; text: "Cost dashboard"; onClicked: Store.openCost() }
                    Btn { iconName: "hand"; text: "Grab session"; onClicked: Store.grabRequested() }
                    Btn { variant: "primary"; iconName: "plus"; text: "New agent"; onClicked: Store.requestNewAgent() }
                }

                ResumeBanner { Layout.fillWidth: true }

                // ---- daily spend alert (setting "Daily spend alert"): informational, nothing is stopped ----
                Rectangle {
                    id: spendBanner
                    readonly property var ds: App.dailySpend
                    property string dismissedDay: ""
                    readonly property string today: Qt.formatDate(Fmt.now, "yyyy-MM-dd")
                    visible: ds.over === true && dismissedDay !== today
                    Layout.fillWidth: true
                    implicitHeight: 48
                    radius: Theme.r5
                    color: Theme.alpha(Theme.warning, 0.08)
                    border.color: Theme.alpha(Theme.warning, 0.4)
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 8
                        spacing: 10
                        Icon { name: "coins"; size: 15; color: Theme.warning }
                        Text {
                            Layout.fillWidth: true
                            text: "Today's spend is " + Fmt.cost(spendBanner.ds.todayUsd) + ", over your daily alert of "
                                  + Fmt.cost(spendBanner.ds.limitUsd) + ". Agents keep running."
                            color: Theme.text
                            font.pixelSize: 13
                            elide: Text.ElideRight
                        }
                        Btn { small: true; variant: "ghost"; text: "Details"; onClicked: Store.openCost() }
                        IconBtn { iconName: "x"; tip: "Dismiss for today"; onClicked: spendBanner.dismissedDay = spendBanner.today }
                    }
                }

                // ---- "use it or lose it" quota banner -------------------------------
                Rectangle {
                    id: quota
                    readonly property var opp: Store.usageOpportunity
                    property string dismissedFor: ""
                    readonly property string key: opp ? opp.key + ":" + String(Store.forecast.updatedAt) : ""
                    visible: opp !== null && dismissedFor !== key
                    Layout.fillWidth: true
                    implicitHeight: quotaCol.implicitHeight + 24
                    radius: Theme.r5
                    color: Theme.alpha(Theme.success, 0.06)
                    border.color: Theme.alpha(Theme.success, 0.35)

                    function hoursText(h) {
                        if (h === undefined || h === null) return ""
                        if (h < 1) return Math.max(1, Math.round(h * 60)) + " min"
                        if (h < 48) return Math.round(h) + " h"
                        return Math.round(h / 24) + " days"
                    }
                    readonly property string line: {
                        if (!opp) return ""
                        const w = opp.w
                        const pct = w.unusedAtReset !== undefined ? Math.round(w.unusedAtReset * 100) : Math.round((1 - (w.projected || w.used || 0)) * 100)
                        return "~" + pct + "% of your " + opp.label + " Claude quota expires in " + hoursText(w.hoursLeft)
                               + " — a good time for Claude-heavy work"
                    }

                    ColumnLayout {
                        id: quotaCol
                        x: 14
                        y: 12
                        width: parent.width - 28
                        spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            Rectangle {
                                Layout.preferredWidth: 28
                                Layout.preferredHeight: 28
                                radius: Theme.rad(8)
                                color: Theme.alpha(Theme.success, 0.15)
                                Icon { anchors.centerIn: parent; name: "zap"; size: 15; color: Theme.success }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: quota.line
                                    color: Theme.text
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: quota.opp && (quota.opp.w.advice || "") !== ""
                                    text: quota.opp ? (quota.opp.w.advice || "") : ""
                                    color: Theme.textMuted
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }
                            IconBtn {
                                Layout.alignment: Qt.AlignTop
                                iconName: "x"
                                tip: "Dismiss"
                                onClicked: quota.dismissedFor = quota.key
                            }
                        }
                        Row {
                            Layout.leftMargin: 38
                            spacing: 8
                            Btn {
                                small: true
                                variant: "tinted"
                                tint: Theme.success
                                iconName: "plus"
                                text: "New agent · " + (Store.topClaudeModel() || "Claude")
                                onClicked: {
                                    Store.pendingEngine = "claude"
                                    Store.pendingModel = Store.topClaudeModel()
                                    Store.requestNewAgent()
                                }
                            }
                            Btn {
                                small: true
                                iconName: "list-todo"
                                text: "Start a backlog"
                                onClicked: Store.newBacklogRequested(Store.currentProject)
                            }
                            Btn {
                                small: true
                                iconName: "scan-search"
                                text: "Improvement search"
                                enabled: Store.currentProject !== ""
                                tipText: Store.currentProject !== "" ? "Scan " + Store.currentProjectName + " for improvements with Claude" : ""
                                onClicked: {
                                    const a = App.startImprovementSearch(Store.currentProject, "claude", Store.topClaudeModel())
                                    if (a) Store.openAgent(a)
                                }
                            }
                            Btn {
                                small: true
                                variant: "ghost"
                                text: "Details"
                                onClicked: Store.usagePopoverRequested()
                            }
                        }
                    }
                }

                // ---- stats -------------------------------------------------------
                GridLayout {
                    Layout.fillWidth: true
                    columns: page.width > 1000 ? 5 : page.width > 760 ? 4 : 2
                    columnSpacing: 12
                    rowSpacing: 12
                    StatTile {
                        Layout.fillWidth: true
                        iconName: "bot"
                        label: "Agents"
                        value: String(mc.listedAgents.length)
                        detail: mc.orchestrators + " orch · " + mc.workers + " workers"
                    }
                    StatTile {
                        Layout.fillWidth: true
                        iconName: "activity"
                        tint: Theme.busy
                        label: "Working"
                        value: String(App.busyCount)
                        detail: App.busyCount > 0 ? "in progress" : "all quiet"
                    }
                    StatTile {
                        Layout.fillWidth: true
                        iconName: "shield-alert"
                        tint: Theme.warning
                        label: "Needs you"
                        value: String(mc.attention.length + Store.pendingSpawnsTotal)
                        detail: Store.pendingSpawnsTotal > 0 ? Fmt.plural(Store.pendingSpawnsTotal, "worker proposal")
                              : mc.openQuestions.length > 0 ? Fmt.plural(mc.openQuestions.length, "open question") : ""
                        highlight: mc.attention.length + Store.pendingSpawnsTotal > 0
                    }
                    StatTile {
                        Layout.fillWidth: true
                        iconName: "coins"
                        tint: Theme.success
                        label: "Spend"
                        value: Fmt.cost(App.totalCostUsd)
                        detail: Fmt.tokens(mc.totalTokens) + " tokens"
                    }
                    StatTile {
                        Layout.fillWidth: true
                        iconName: "calendar"
                        tint: Theme.success
                        label: "Spend today"
                        value: Fmt.cost(App.dailySpend.todayUsd)
                        detail: Fmt.tokens(App.dailySpend.todayTokens) + " tokens"
                        highlight: App.dailySpend.over === true
                        TapHandler { onTapped: Store.openCost() }
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                    }
                }

                // ---- attention -------------------------------------------------
                ColumnLayout {
                    visible: mc.attention.length > 0 || Store.pendingSpawnsTotal > 0
                    Layout.fillWidth: true
                    spacing: 8
                    SectionHeader {
                        Layout.fillWidth: true
                        text: "Needs your attention"
                        detail: String(mc.attention.length + Store.pendingSpawnsTotal)
                    }
                    SpawnConfirmPanel {
                        Layout.fillWidth: true
                        orchestratorId: ""
                        autoHide: true
                        maxListHeight: 420
                    }
                    Repeater {
                        model: mc.attention.filter(e => e.type === "approval")
                        delegate: ApprovalCard {
                            required property var modelData
                            Layout.fillWidth: true
                            compact: true
                            showAgent: true
                            agent: modelData.agent
                            requestId: modelData.requestId
                            title: modelData.title
                            summary: modelData.text
                            detail: modelData.detail
                        }
                    }
                    Repeater {
                        model: mc.attention.filter(e => e.type !== "approval")
                        delegate: AttentionRow {
                            required property var modelData
                            Layout.fillWidth: true
                            entry: modelData
                        }
                    }
                }

                // ---- projects ---------------------------------------------------------
                RowLayout {
                    visible: mc.projectGroups.length > 0
                    Layout.fillWidth: true
                    spacing: 10
                    SectionHeader {
                        Layout.fillWidth: true
                        text: "Projects"
                        detail: String(mc.projectGroups.length)
                    }
                    Segmented {
                        visible: Store.currentProject !== ""
                        stretch: false
                        segmentHeight: 24
                        options: [
                            { value: false, label: "All projects", icon: "layers" },
                            { value: true, label: Store.currentProjectName, icon: "folder" }
                        ]
                        value: mc.onlyCurrent
                        onActivated: (v) => mc.onlyCurrent = v
                    }
                }

                Repeater {
                    model: mc.projectGroups
                    delegate: ColumnLayout {
                        id: proj
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 10

                        ProjectContextMenu {
                            id: projMenu
                            projectPath: proj.modelData.path
                            onNewAgentRequested: (p) => Store.requestNewAgent(p)
                            onEditContextRequested: (p) => Store.projectContextRequested(p)
                            onWorkflowBuilderRequested: (p) => Store.draftWorkflow(p)
                            onOverviewRequested: (p) => Store.openProject(p)
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            MouseArea {
                                id: projTitle
                                Layout.preferredWidth: titleRow.implicitWidth
                                Layout.preferredHeight: 24
                                hoverEnabled: true
                                acceptedButtons: Qt.LeftButton | Qt.RightButton
                                cursorShape: Qt.PointingHandCursor
                                onClicked: (m) => m.button === Qt.RightButton ? projMenu.popup() : Store.openProject(proj.modelData.path)
                                Row {
                                    id: titleRow
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 8
                                    ProjectTile { name: proj.modelData.name; size: 22; anchors.verticalCenter: parent.verticalCenter }
                                    Text {
                                        width: Math.min(implicitWidth, 320)
                                        elide: Text.ElideRight
                                        text: proj.modelData.name
                                        color: projTitle.containsMouse ? Theme.accentHover : Theme.text
                                        font.pixelSize: 14
                                        font.weight: Font.DemiBold
                                        anchors.verticalCenter: parent.verticalCenter
                                    }
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                Layout.maximumWidth: Math.ceil(implicitWidth)
                                elide: Text.ElideMiddle
                                text: App.shortenPath(proj.modelData.path)
                                color: Theme.textFaint
                                font.pixelSize: 12
                                font.family: Theme.fontMono
                            }
                            Text {
                                text: "· " + Fmt.plural(proj.modelData.agents.length, "agent")
                                color: Theme.textFaint
                                font.pixelSize: 12
                            }
                            CountBadge {
                                count: Store.attention[proj.modelData.path] || 0
                                tint: Theme.warning
                                iconName: "shield-alert"
                            }
                            Item { Layout.fillWidth: true }
                            Btn {
                                small: true
                                variant: "ghost"
                                iconName: "layout-grid"
                                text: "Overview"
                                onClicked: Store.openProject(proj.modelData.path)
                            }
                            Btn {
                                small: true
                                variant: "ghost"
                                iconName: "plus"
                                text: "Agent here"
                                onClicked: Store.requestNewAgent(proj.modelData.path)
                            }
                            IconBtn {
                                iconName: "more"
                                tip: "Project actions"
                                onClicked: projMenu.popup(this, 0, height + 4)
                            }
                        }

                        Flow {
                            id: grid
                            Layout.fillWidth: true
                            spacing: 12
                            readonly property int cols: Math.max(1, Math.floor((width + spacing) / (300 + spacing)))
                            readonly property real cardW: Math.floor((width - (cols - 1) * spacing) / cols)
                            Repeater {
                                model: proj.modelData.agents
                                delegate: AgentCard {
                                    required property var modelData
                                    width: grid.cardW
                                    height: 200
                                    agent: modelData.agent
                                    onContextMenuRequested: (a) => { ctxMenu.agent = a; ctxMenu.popup() }
                                }
                            }
                        }
                    }
                }

                ColumnLayout {
                    visible: mc.listedAgents.length === 0
                    Layout.fillWidth: true
                    spacing: 10

                    // empty state
                    Rectangle {
                        visible: mc.listedAgents.length === 0
                        Layout.fillWidth: true
                        implicitHeight: 220
                        radius: Theme.r5
                        color: "transparent"
                        border.color: Theme.border
                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 12
                            Rectangle {
                                Layout.alignment: Qt.AlignHCenter
                                implicitWidth: 44; implicitHeight: 44; radius: Theme.rad(12)
                                gradient: Gradient {
                                    orientation: Gradient.Horizontal
                                    GradientStop { position: 0; color: Theme.orchA }
                                    GradientStop { position: 1; color: Theme.orchB }
                                }
                                Icon { anchors.centerIn: parent; name: "glyph-orch"; size: 24; color: "#ffffff" }
                            }
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: "Start your first agent"
                                color: Theme.text
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                            }
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: "Spin up Claude Code or Command Code, or an orchestrator that runs a team of workers."
                                color: Theme.textMuted
                                font.pixelSize: 13
                            }
                            Row {
                                Layout.alignment: Qt.AlignHCenter
                                spacing: 8
                                Btn { variant: "primary"; iconName: "plus"; text: "New agent"; shortcutHint: "Ctrl+N"; onClicked: Store.requestNewAgent() }
                                Btn { iconName: "hand"; text: "Grab a session"; shortcutHint: "Ctrl+G"; onClicked: Store.grabRequested() }
                            }
                        }
                    }
                }
            }
        }

        // ---- global comms ----------------------------------------------------
        Rectangle {
            visible: mc.width >= 1000
            Layout.fillHeight: true
            Layout.preferredWidth: 1
            color: Theme.border
        }
        Rectangle {
            visible: mc.width >= 1000
            Layout.fillHeight: true
            Layout.preferredWidth: 360
            color: Theme.bgSidebar

            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 56
                    Layout.leftMargin: 16
                    Layout.rightMargin: 12
                    spacing: 8
                    Icon { name: "radio"; size: 16; color: Theme.textMuted }
                    Text {
                        Layout.fillWidth: true
                        text: "Comms"
                        color: Theme.text
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    CountBadge { count: mc.openQuestions.length; tint: Theme.warning; iconName: "help-circle" }
                    Text { text: Fmt.plural(App.comms.count, "message"); color: Theme.textFaint; font.pixelSize: 12 }
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
                CommsFeed {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: 8
                    filterEnabled: false
                }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
                CommsComposer {
                    Layout.fillWidth: true
                    Layout.margins: 12
                    targets: mc.listedAgents
                    preferred: App.currentAgent
                }
            }
        }
    }
}
