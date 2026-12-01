import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Ctrl+K: jump to agents and run actions with fuzzy search.
Popup {
    id: pal
    parent: Overlay.overlay
    modal: true
    focus: true
    padding: 0
    width: 620
    height: col.implicitHeight
    x: Math.round((parent.width - width) / 2)
    y: Math.round(parent.height * 0.12)
    scale: Store.uiScale
    transformOrigin: Popup.Top
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    property int current: 0
    property var items: []

    signal actionRequested(string action)

    Overlay.modal: Rectangle { color: Qt.rgba(0.02, 0.02, 0.03, 0.5) }
    enter: Transition {
        ParallelAnimation {
            NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 120 }
            NumberAnimation { property: "scale"; from: Store.uiScale * 0.98; to: Store.uiScale; duration: 140; easing.type: Easing.OutCubic }
        }
    }
    exit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 80 } }

    function allItems() {
        const out = []
        const cur = App.currentAgent
        const ordered = Store.orderedAgents
        const visible = Store.visibleAgents
        for (let i = 0; i < ordered.length; ++i) {
            const a = ordered[i]
            const vi = visible.indexOf(a)
            out.push({
                group: "Agents", kind: "agent", agent: a, title: a.name,
                subtitle: (a.title !== "" ? a.title + " · " : "") + Theme.roleLabel(a.role) + " · " + Theme.engineShort(a.engine) + " · " + Theme.statusLabel(a.status) + " · " + App.shortenPath(a.cwd),
                shortcut: vi >= 0 && vi < 9 ? "Ctrl+" + (vi + 1) : ""
            })
        }
        const act = (title, action, icon, shortcut, subtitle) =>
            ({ group: "Actions", kind: "action", action: action, icon: icon, title: title, subtitle: subtitle || "", shortcut: shortcut || "" })
        out.push(act("Ask Orchestrator", "helper", "sparkles", "F1", "Help agent — how-tos, and it can set things up for you"))
        out.push(act("New agent", "new", "plus", "Ctrl+N", "Start a Claude Code or Command Code agent"))
        out.push(act("Grab session", "grab", "hand", "Ctrl+G", "Take over a session running in another terminal"))
        out.push(act("Mission Control", "mission", "layout-grid", "Ctrl+M", "All agents, attention queue and comms"))
        if (App.power.armed)
            out.push(act("Cancel power off when finished", "powerCancel", "power", "", App.power.phase === "countdown" ? "Countdown running: " + App.power.secondsLeft + " s" : "Armed"))
        else
            out.push(act("Power off when finished…", "power", "power", "", "Power off, hibernate or quit once every agent is done"))
        if ((App.lastSession.count || 0) > 0)
            out.push(act("Resume all agents from last time", "resumeAll", "play", "", Fmt.plural(App.lastSession.count, "agent") + ", each in its own saved session"))
        out.push(act("Switch project…", "switcher", "chevrons-up-down", "Ctrl+P", "Currently " + (Store.allProjects ? "all projects" : Store.currentProjectName)))
        out.push(act("Workflows", "workflows", "workflow", "Ctrl+Shift+W", "Team playbooks for orchestrators"))
        out.push(act("Goals", "goals", "target", "", "Long-running objectives for a single agent"))
        out.push(act("New goal…", "newGoal", "target", "", "One agent pursues an objective over many turns"))
        out.push(act("Backlogs", "backlogs", "list-todo", "", "Queues of work done by experts"))
        out.push(act("New backlog…", "newBacklog", "plus"))
        out.push(act("Experts", "experts", "graduation-cap", "", "Agent presets: preprompt, skills"))
        out.push(act("Build an expert with AI…", "buildExpert", "sparkles"))
        out.push(act("Screenshots", "screenshots", "images"))
        out.push(act("Search all chats", "searchChats", "search", "Ctrl+Shift+F", "Find text in every agent's conversation"))
        out.push(act("Code map", "codeMap", "code-graph"))
        out.push(act("Cost dashboard", "cost", "coins", "", "Spend by day, project, engine, model and agent"))
        out.push(act("Products", "products", "blocks", "", "Subprojects and smart dispatch"))
        out.push(act("Usage", "usage", "activity", "", "Claude limits, Command Code and Cursor Agent plan usage"))
        if (App.cmdAvailable) out.push(act("Refresh Command Code usage", "cmdUsage", "refresh", "", "Reads /usage in a hidden Command Code session"))
        if (App.cursorAvailable) out.push(act("Refresh Cursor Agent usage", "cursorUsage", "refresh", "", "Reads the signed-in Cursor plan"))
        out.push(act("Approvals settings", "approvals", "shield-check", "", "What agents may change without asking"))
        if (Store.currentProject !== "") {
            out.push(act("Project overview: " + Store.currentProjectName, "projectOverview", "layout-grid", "", "Branches, teams and agents"))
            out.push(act("Project context: " + Store.currentProjectName, "projectContext", "book-open", "", "Notes every agent in this project gets"))
            out.push(act("Project defaults: " + Store.currentProjectName, "projectDefaults", "settings", "", "Engine, model, effort and permissions for new agents here"))
            out.push(act("Clean up merged branches: " + Store.currentProjectName, "cleanupMerged", "trash", "", "Remove merged orch/* branches and their worktrees"))
        }
        if (!Store.allProjects) out.push(act("Show all projects in the sidebar", "allProjects", "layers", ""))
        out.push(act("New shell terminal", "shell", "square-terminal", "Ctrl+T"))
        if (cur) {
            if (cur.busy) out.push(act("Interrupt " + cur.name, "interrupt", "circle-stop", "", "Stop the current turn"))
            out.push(act((cur.alive ? "Stop " : "Resume ") + cur.name, cur.alive ? "stop" : "resume", cur.alive ? "power" : "rotate-ccw"))
            out.push(act("Open " + cur.name + " in terminal", "terminal", "terminal"))
            out.push(act("Rename " + cur.name, "rename", "pencil", "F2"))
            out.push(act("Ask " + cur.name + " a side question", "btw", "message-circle-question", "Ctrl+Shift+B", "btw — doesn't interrupt the current turn"))
            out.push(act("Copy session ID", "copySession", "copy", "", cur.sessionId))
            out.push(act("Copy conversation with " + cur.name, "copyConversation", "copy", "", "The whole conversation as markdown"))
            out.push(act("Export " + cur.name + " as Markdown…", "exportConversation", "save", "", "Save the conversation to a .md file"))
            out.push(act("Rewind " + cur.name + "…", "rewind", "rotate-ccw", "", "Go back to before your last message (code and/or conversation)"))
            out.push(act("Power off when " + cur.name + " finishes", "powerAgent", "power", "", "Uses your last choice (power off / hibernate / quit)"))
            out.push(act("Ask " + cur.name + " for screenshots…", "askScreenshots", "camera"))
            if (Object.keys(App.workspace.productFor(cur.cwd)).length > 0)
                out.push(act("Dispatch " + cur.name + "'s change to siblings…", "dispatch", "split"))
        }
        out.push(act("Export all chats…", "exportAllChats", "save", "", "Every conversation into a folder: chats.jsonl (for AI training) and one .md each"))
        out.push(act(Store.inspectorVisible ? "Hide inspector" : "Show inspector", "inspector", "panel-right", "Ctrl+I"))
        out.push(act("Zoom in", "zoomIn", "plus", "Ctrl+=", "Currently " + Math.round(Store.uiScale * 100) + "%"))
        out.push(act("Zoom out", "zoomOut", "chevron-down", "Ctrl+-"))
        out.push(act("Reset zoom", "zoomReset", "rotate-ccw", "Ctrl+0"))
        out.push(act("Settings", "settings", "settings", "Ctrl+,"))
        out.push(act("Close window", "closeWindow", "x", "", "Agents keep running in the Orchestrator server; open the app again to come back"))
        out.push(act("Quit Orchestrator", "quitServer", "power", "", "Stops every agent and the server; \"Resume all\" brings them back next time"))
        for (const g of Store.projects) {
            if (g.path === Store.currentProject && !Store.allProjects) continue
            out.push({ group: "Projects", kind: "project", path: g.path, icon: "folder", title: "Open project: " + g.name,
                       subtitle: App.shortenPath(g.path) + " · " + Fmt.plural(g.agents.length, "agent"), shortcut: "" })
        }
        return out
    }

    function refilter() {
        const q = search.text.trim()
        const all = allItems()
        if (q === "") {
            items = all
        } else {
            items = all
                .map(it => ({ it: it, score: Math.max(Ui.fuzzyScore(q, it.title) + 40, Ui.fuzzyScore(q, it.title + " " + it.subtitle)) }))
                .filter(x => x.score >= 0)
                .sort((a, b) => b.score - a.score)
                .map(x => x.it)
        }
        current = 0
        list.positionViewAtBeginning()
    }

    function run(idx) {
        const it = items[idx]
        if (!it) return
        close()
        if (it.kind === "agent") Store.openAgent(it.agent)
        else if (it.kind === "project") Store.selectProject(it.path)
        else actionRequested(it.action)
    }

    onAboutToShow: { search.text = ""; refilter() }
    onOpened: search.forceActiveFocus()

    background: Rectangle {
        color: Theme.popup
        radius: Theme.rad(14)
        border.color: Theme.borderStrong
        Shadow { radius: Theme.rad(14); layers: 8; strength: 0.07; offsetY: 10 }
    }

    contentItem: ColumnLayout {
        id: col
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 52
            Layout.leftMargin: 16
            Layout.rightMargin: 14
            spacing: 10
            Icon { name: "search"; size: 17; color: Theme.textMuted }
            TextField {
                id: search
                Layout.fillWidth: true
                background: null
                color: Theme.text
                font.pixelSize: 15
                placeholderText: "Search agents and actions…"
                placeholderTextColor: Theme.textFaint
                selectionColor: Theme.alpha(Theme.accent, 0.45)
                leftPadding: 0
                onTextChanged: pal.refilter()
                Keys.onPressed: (e) => {
                    if (e.key === Qt.Key_Down) { pal.current = Math.min(pal.items.length - 1, pal.current + 1); list.positionViewAtIndex(pal.current, ListView.Contain); e.accepted = true }
                    else if (e.key === Qt.Key_Up) { pal.current = Math.max(0, pal.current - 1); list.positionViewAtIndex(pal.current, ListView.Contain); e.accepted = true }
                    else if (e.key === Qt.Key_Return || e.key === Qt.Key_Enter) { pal.run(pal.current); e.accepted = true }
                    else if (e.key === Qt.Key_K && (e.modifiers & Qt.ControlModifier)) { pal.close(); e.accepted = true }
                }
            }
            Kbd { keys: "Esc" }
        }
        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 404)
            Layout.topMargin: 2
            Layout.bottomMargin: 6
            clip: true
            model: pal.items
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {}
            delegate: Item {
                id: row
                required property var modelData
                required property int index
                readonly property bool isCurrent: index === pal.current
                readonly property bool showHeader: index === 0 || pal.items[index - 1].group !== modelData.group
                width: list.width
                height: 42 + (showHeader ? 28 : 0)
                Text {
                    visible: row.showHeader
                    x: 18
                    y: row.index === 0 ? 8 : 12
                    text: row.modelData.group.toUpperCase()
                    color: Theme.textFaint
                    font.pixelSize: 10
                    font.weight: Font.DemiBold
                    font.letterSpacing: 0.9
                }
                Rectangle {
                    id: hl
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 42
                    anchors.leftMargin: 6
                    anchors.rightMargin: 6
                    radius: Theme.r3
                    color: row.isCurrent ? Theme.selected : "transparent"
                }
                MouseArea {
                    anchors.fill: hl
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: pal.current = row.index
                    onClicked: pal.run(row.index)
                }
                RowLayout {
                    anchors.fill: hl
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 12
                    Item {
                        Layout.preferredWidth: 24
                        Layout.preferredHeight: 24
                        EngineMark {
                            visible: row.modelData.kind === "agent"
                            anchors.centerIn: parent
                            engine: row.modelData.agent ? row.modelData.agent.engine : "claude"
                            role: row.modelData.agent ? row.modelData.agent.role : ""
                            size: 22
                        }
                        ProjectTile {
                            visible: row.modelData.kind === "project"
                            anchors.centerIn: parent
                            name: row.modelData.title.replace("Open project: ", "")
                            size: 22
                        }
                        Rectangle {
                            visible: row.modelData.kind === "action"
                            anchors.fill: parent
                            radius: Theme.rad(6)
                            color: Theme.surfaceRaised
                            border.color: Theme.border
                            Icon { anchors.centerIn: parent; name: row.modelData.icon || ""; size: 13; color: row.isCurrent ? Theme.text : Theme.textMuted }
                        }
                    }
                    Text {
                        Layout.maximumWidth: row.width * 0.6
                        elide: Text.ElideRight
                        text: row.modelData.title
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.Medium
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.modelData.subtitle
                        color: Theme.textFaint
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                    StatusDot {
                        visible: row.modelData.kind === "agent"
                        status: row.modelData.agent ? row.modelData.agent.status : ""
                        size: 7
                    }
                    Kbd { visible: row.modelData.shortcut !== ""; keys: row.modelData.shortcut }
                }
            }

            EmptyState {
                visible: list.count === 0
                anchors.centerIn: parent
                iconName: "search"
                title: "No results"
                body: "Nothing matches “" + search.text + "”."
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border }
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            Layout.leftMargin: 16
            Layout.rightMargin: 16
            spacing: 14
            Row { spacing: 6; Kbd { keys: "↑+↓" } Text { text: "navigate"; color: Theme.textFaint; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter } }
            Row { spacing: 6; Kbd { keys: "↵" } Text { text: "open"; color: Theme.textFaint; font.pixelSize: 11; anchors.verticalCenter: parent.verticalCenter } }
            Item { Layout.fillWidth: true }
            Text { text: Fmt.plural(pal.items.length, "result"); color: Theme.textFaint; font.pixelSize: 11 }
        }
    }
}
