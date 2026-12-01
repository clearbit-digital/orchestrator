pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Live view of one goal: objective, status + reason, progress, turn counter with editable cap,
// the agent's todo list (notes on hover / click), "Add todo", Pause / Resume / Stop. Parallel goals:
// each open todo can also be started by hand right away (ignores the block order and the parallel limit).
// Compact enough for the inspector or above the transcript.
//   GoalPanel { goalId: App.goals.goalForAgent(agent.id); visible: goalId !== "" }
Rectangle {
    id: gp
    property string goalId: ""
    property bool showObjective: true
    property bool showAgent: false            // agent link (off when mounted inside that agent's view)
    property bool framed: true                // card look; false = flat (fills a side panel)
    property int maxListHeight: 320
    property int rev: 0
    property var goal: (rev, goalId !== "" ? App.goals.goal(goalId) : ({}))    // overridable for previews
    signal openAgentRequested(string agentId)

    readonly property var todos: goal.todos || []
    readonly property bool parallel: goal.parallel === true
    // parallel goals: [{block, todos, done, total, current}] in block order
    readonly property var blocks: {
        if (!parallel) return []
        const map = {}
        for (const t of todos) {
            const b = t.block || 1
            if (!map[b]) map[b] = { block: b, todos: [], done: 0, total: 0 }
            map[b].todos.push(t)
            if (t.status !== "dropped") map[b].total++
            if (t.status === "done") map[b].done++
        }
        const out = Object.keys(map).map(k => map[k]).sort((a, b) => a.block - b.block)
        for (const b of out) b.current = b.block === goal.block
        return out
    }
    readonly property string status: goal.status || "stopped"
    readonly property bool finished: status === "done" || status === "stopped"
    readonly property int turns: goal.turns || 0
    readonly property int maxTurns: goal.maxTurns || 30
    readonly property var agent: goal.agentId ? (App.agents.count, App.agentById(goal.agentId)) : null
    // what the goal's agent and its workers have spent (UsageLedger; also what removed workers spent)
    property int spendRev: 0
    readonly property string spentText: (spendRev, rev, goalId !== "" ? Fmt.spent(App.goalSpend(goalId)) : "")

    Connections {
        target: App.goals
        function onGoalChanged(id) { if (id === gp.goalId) gp.rev++ }
        function onGoalsChanged() { gp.rev++ }
    }
    Connections { target: App; function onDailySpendChanged() { gp.spendRev++ } }

    function addTodo() {
        const t = todoField.text.trim()
        if (t === "") return
        App.goals.addTodo(goalId, t)
        todoField.text = ""
    }
    function startTodo(todoId) {
        const err = App.goals.startTodo(goalId, todoId)
        if (err && err !== "") Store.toast("Couldn't start the todo", err, "", "error")
    }
    function commitTurns() {
        const n = parseInt(turnsField.text)
        if (!isNaN(n) && n > 0 && n !== maxTurns) App.goals.setMaxTurns(goalId, n)
        editingTurns = false
    }
    property bool editingTurns: false

    implicitWidth: 340
    implicitHeight: col.implicitHeight + (framed ? 28 : 8)
    radius: Theme.rad(framed ? Theme.r4 : 0)
    color: framed ? Theme.surface : "transparent"
    border.color: framed ? (status === "active" ? Theme.alpha(Theme.busy, 0.3) : Theme.border) : "transparent"

    ConfirmActionDialog {
        id: stopDialog
        title: "Stop this goal?"
        message: "The agent stops being pushed to continue. Its session stays, so you can keep talking to it — but the goal can't be resumed."
        confirmText: "Stop goal"
        confirmIcon: "square"
        onConfirmed: { close(); App.goals.stop(gp.goalId) }
    }

    GoalAgentDialog { id: agentDialog; goalId: gp.goalId }

    ColumnLayout {
        id: col
        x: gp.framed ? 14 : 0
        y: gp.framed ? 14 : 4
        width: parent.width - (gp.framed ? 28 : 0)
        spacing: 10

        // ---- header -----------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Icon { name: "target"; size: 15; color: gp.status === "active" ? Theme.busy : Theme.textMuted }
            Text {
                text: "Goal"
                color: Theme.text
                font.pixelSize: 13
                font.weight: Font.DemiBold
            }
            GoalStatusPill { status: gp.status }
            Text {
                visible: text !== ""
                text: gp.spentText
                color: Theme.textFaint
                font.pixelSize: 11
            }
            Item { Layout.fillWidth: true }
            IconBtn {
                visible: !gp.finished
                boxSize: 26
                iconSize: 14
                iconName: "bot"
                tip: "Change the agent doing the todos…"
                onClicked: agentDialog.openFor(gp.goal)
            }
            IconBtn {
                visible: !gp.finished
                boxSize: 26
                iconSize: 14
                iconName: gp.status === "active" ? "pause" : "play"
                tip: gp.status === "active" ? "Pause — finish this turn, then wait" : "Resume — continue with the next open todo"
                onClicked: gp.status === "active" ? App.goals.pause(gp.goalId) : App.goals.resume(gp.goalId)
            }
            IconBtn {
                visible: !gp.finished
                boxSize: 26
                iconSize: 13
                iconName: "square"
                tip: "Stop goal…"
                hoverColor: Theme.alpha(Theme.danger, 0.14)
                iconColor: hovered ? Theme.danger : Theme.textMuted
                onClicked: stopDialog.open()
            }
        }

        Text {
            visible: gp.showObjective
            Layout.fillWidth: true
            text: gp.goal.objective || ""
            color: Theme.textSecondary
            font.pixelSize: 13
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
            lineHeight: 1.2
        }

        // reason
        RowLayout {
            visible: (gp.goal.statusReason || "") !== "" && gp.status !== "done"
            Layout.fillWidth: true
            spacing: 6
            Icon {
                name: gp.status === "paused" ? "alert-circle" : "info"
                size: 12
                color: gp.status === "paused" ? Theme.warning : Theme.textFaint
            }
            Text {
                Layout.fillWidth: true
                text: gp.goal.statusReason || ""
                color: gp.status === "paused" ? Theme.warning : Theme.textFaint
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }

        // summary (done)
        Rectangle {
            visible: (gp.goal.summary || "") !== ""
            Layout.fillWidth: true
            implicitHeight: sumText.implicitHeight + 16
            radius: Theme.r2
            color: Theme.alpha(Theme.success, 0.06)
            border.color: Theme.alpha(Theme.success, 0.22)
            Text {
                id: sumText
                x: 10
                y: 8
                width: parent.width - 20
                text: gp.goal.summary || ""
                color: Theme.textSecondary
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }

        // ---- progress + turns ------------------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 6
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text {
                    text: (gp.goal.done || 0) + " / " + (gp.goal.total || 0) + " todos"
                    color: Theme.textMuted
                    font.pixelSize: 11
                }
                Item { Layout.fillWidth: true }
                Text {
                    text: "Turn " + gp.turns + " of"
                    color: Theme.textMuted
                    font.pixelSize: 11
                }
                // editable cap
                Item {
                    implicitWidth: gp.editingTurns ? 46 : capBtn.implicitWidth
                    implicitHeight: 20
                    AbstractButton {
                        id: capBtn
                        visible: !gp.editingTurns
                        anchors.verticalCenter: parent.verticalCenter
                        implicitWidth: capText.implicitWidth + 10
                        implicitHeight: 20
                        hoverEnabled: true
                        enabled: !gp.finished
                        onClicked: {
                            turnsField.text = String(gp.maxTurns)
                            gp.editingTurns = true
                            Qt.callLater(() => { turnsField.forceActiveFocus(); turnsField.selectAll() })
                        }
                        background: Rectangle {
                            radius: Theme.rad(4)
                            color: capBtn.hovered ? Theme.hover : "transparent"
                            border.color: capBtn.hovered ? Theme.borderStrong : Theme.border
                        }
                        contentItem: Text {
                            id: capText
                            text: gp.maxTurns
                            color: Theme.text
                            font.pixelSize: 11
                            font.family: Theme.fontMono
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        Tip { visible: capBtn.hovered; text: "Turn cap — click to change" }
                    }
                    Field {
                        id: turnsField
                        visible: gp.editingTurns
                        anchors.fill: parent
                        implicitHeight: 20
                        leftPadding: 4
                        rightPadding: 4
                        horizontalAlignment: TextInput.AlignHCenter
                        mono: true
                        font.pixelSize: 11
                        validator: IntValidator { bottom: 1; top: 500 }
                        onAccepted: gp.commitTurns()
                        onActiveFocusChanged: if (!activeFocus && gp.editingTurns) gp.commitTurns()
                        Keys.onEscapePressed: gp.editingTurns = false
                    }
                }
            }
            // todos bar
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 5
                radius: Theme.rad(2.5)
                color: Theme.surfaceActive
                Rectangle {
                    width: (gp.goal.total || 0) > 0 ? Math.max(5, parent.width * gp.goal.done / gp.goal.total) : 0
                    height: parent.height
                    radius: Theme.rad(2.5)
                    color: gp.status === "done" ? Theme.success : gp.status === "active" ? Theme.busy : Theme.textMuted
                    Behavior on width { NumberAnimation { duration: Theme.durSlow; easing.type: Easing.OutCubic } }
                }
            }
            // turns bar (thin)
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 2
                radius: Theme.rad(1)
                color: Theme.surfaceActive
                Rectangle {
                    readonly property real f: Math.min(1, gp.turns / Math.max(1, gp.maxTurns))
                    width: parent.width * f
                    height: parent.height
                    radius: Theme.rad(1)
                    color: f > 0.85 ? Theme.warning : Theme.textFaint
                }
            }
        }

        // ---- todos ------------------------------------------------------------------------------
        Flickable {
            id: todoFlick
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(todoCol.implicitHeight, gp.maxListHeight)
            contentHeight: todoCol.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: contentHeight > height
            ScrollBar.vertical: AppScrollBar {}
            Column {
                id: todoCol
                width: todoFlick.width - (todoFlick.interactive ? 8 : 0)
                spacing: 1
                Repeater {
                    model: gp.parallel ? [] : gp.todos
                    delegate: GoalTodoRow {
                        required property var modelData
                        width: todoCol.width
                        todo: modelData
                    }
                }
                Repeater {
                    model: gp.blocks
                    delegate: Column {
                        id: blk
                        required property var modelData
                        width: todoCol.width
                        spacing: 1
                        RowLayout {
                            width: blk.width
                            height: 24
                            spacing: 6
                            Rectangle {
                                Layout.preferredWidth: 6
                                Layout.preferredHeight: 6
                                radius: Theme.rad(3)
                                color: blk.modelData.done === blk.modelData.total ? Theme.success
                                     : blk.modelData.current ? Theme.busy : Theme.textDisabled
                            }
                            Text {
                                text: "Block " + blk.modelData.block
                                color: blk.modelData.current ? Theme.text : Theme.textMuted
                                font.pixelSize: 11
                                font.weight: Font.DemiBold
                                font.letterSpacing: 0.3
                            }
                            Text {
                                Layout.fillWidth: true
                                text: (blk.modelData.total > 1 ? Fmt.plural(blk.modelData.total, "todo") + " in parallel" : "on its own")
                                      + " · " + blk.modelData.done + "/" + blk.modelData.total + " done"
                                      + (blk.modelData.current && gp.goal.awaitingLead ? " · lead reviewing" : "")
                                color: Theme.textFaint
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }
                        }
                        Repeater {
                            model: blk.modelData.todos
                            delegate: GoalTodoRow {
                                required property var modelData
                                width: blk.width
                                todo: modelData
                                startEnabled: !gp.finished
                                onOpenAgentRequested: (id) => gp.openAgentRequested(id)
                                onStartRequested: (id) => gp.startTodo(id)
                            }
                        }
                    }
                }
                Text {
                    wrapMode: Text.Wrap
                    visible: gp.todos.length === 0
                    width: todoCol.width
                    text: gp.finished ? "No todos." : gp.parallel ? "The lead hasn't planned the blocks yet." : "The agent hasn't planned its todos yet."
                    color: Theme.textFaint
                    font.pixelSize: 12
                    font.italic: true
                    topPadding: 4
                    bottomPadding: 4
                }
            }
        }

        // ---- add todo ------------------------------------------------------------------------------
        RowLayout {
            visible: !gp.finished
            Layout.fillWidth: true
            spacing: 6
            Field {
                id: todoField
                Layout.fillWidth: true
                implicitHeight: 28
                iconName: "plus"
                font.pixelSize: 12
                placeholderText: "Add a todo for the agent"
                onAccepted: gp.addTodo()
            }
        }

        // ---- agent ---------------------------------------------------------------------------------
        AbstractButton {
            id: agentLink
            visible: gp.showAgent && gp.goal.agentId !== undefined && gp.goal.agentId !== ""
            Layout.fillWidth: true
            implicitHeight: 36
            hoverEnabled: true
            enabled: gp.agent !== null
            onClicked: gp.openAgentRequested(gp.goal.agentId)
            background: Rectangle {
                radius: Theme.r2
                color: agentLink.hovered ? Theme.surfaceHover : Theme.surfaceRaised
                border.color: agentLink.hovered ? Theme.borderStrong : Theme.border
            }
            contentItem: RowLayout {
                spacing: 8
                Item { Layout.preferredWidth: 1 }
                EngineMark { visible: gp.agent !== null; engine: gp.agent ? gp.agent.engine : "claude"; size: 20 }
                Text {
                    Layout.fillWidth: true
                    text: gp.agent ? gp.agent.name + (gp.agent.statusText ? " · " + gp.agent.statusText : " · " + Theme.statusLabel(gp.agent.status)) : "Agent no longer in the app"
                    color: gp.agent ? Theme.textSecondary : Theme.textFaint
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
                StatusDot { visible: gp.agent !== null; status: gp.agent ? gp.agent.status : "stopped"; size: 7 }
                Icon { visible: gp.agent !== null; name: "arrow-right"; size: 13; color: Theme.textFaint }
                Item { Layout.preferredWidth: 2 }
            }
        }
    }
}
