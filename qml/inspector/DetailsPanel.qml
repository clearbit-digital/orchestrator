import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Orchestrator

// Session facts for the current agent.
Flickable {
    id: dp
    property var agent: null
    readonly property bool isOrch: agent !== null && agent.role === "orchestrator"
    contentHeight: col.implicitHeight + 24
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: AppScrollBar {}

    component KV: RowLayout {
        id: kv
        property string k
        property string v
        property bool mono: false
        property bool copyable: false
        Layout.fillWidth: true
        spacing: 8
        Text {
            Layout.preferredWidth: 92
            Layout.alignment: Qt.AlignTop
            text: kv.k
            color: Theme.textFaint
            font.pixelSize: 12
        }
        Text {
            Layout.fillWidth: true
            text: kv.v === "" ? "—" : kv.v
            color: Theme.textSecondary
            font.pixelSize: 12
            font.family: kv.mono ? Theme.fontMono : Theme.fontSans
            wrapMode: Text.WrapAnywhere
        }
        IconBtn {
            visible: kv.copyable && kv.v !== ""
            boxSize: 20
            iconSize: 12
            iconName: "copy"
            tip: "Copy"
            onClicked: { App.copyToClipboard(kv.v); Store.toast("Copied", kv.v, "", "success") }
        }
    }

    ColumnLayout {
        id: col
        x: 16
        y: 14
        width: dp.width - 32
        spacing: 10

        SectionHeader { Layout.fillWidth: true; text: "Session" }
        KV { k: "Session ID"; v: dp.agent ? dp.agent.sessionId : ""; mono: true; copyable: true }
        KV { k: "Engine"; v: dp.agent ? dp.agent.engineLabel : "" }
        KV { k: "Role"; v: dp.agent ? Theme.roleLabel(dp.agent.role) : "" }
        KV { k: "Model"; v: dp.agent ? (dp.agent.model || "default") : ""; mono: true }
        KV {
            k: "Effort"
            v: !dp.agent ? "" : dp.agent.effortLevels.length === 0 ? "not supported by this model"
               : dp.agent.effort !== "" ? Theme.effortLabel(dp.agent.effort)
               : "default (" + Theme.effortLabel(App.defaultEffort(dp.agent.engine, dp.agent.model)).toLowerCase() + ")"
        }
        KV { k: "Permissions"; v: dp.agent ? Theme.permissionModeLabel(dp.agent.permissionMode) + " (" + dp.agent.permissionMode + ")" : "" }
        KV { k: "Directory"; v: dp.agent ? App.shortenPath(dp.agent.cwd) : ""; mono: true; copyable: true }
        KV {
            visible: dp.agent !== null && dp.agent.workflowId !== ""
            k: "Workflow"
            v: {
                if (!dp.agent || dp.agent.workflowId === "") return ""
                const w = App.workspace.workflow(dp.agent.workflowId)
                return w && w.name ? w.name : dp.agent.workflowId
            }
        }
        RowLayout {
            visible: dp.agent !== null && (dp.agent.worktreeBranch || "") !== ""
            Layout.fillWidth: true
            spacing: 8
            Text {
                Layout.preferredWidth: 92
                text: "Worktree"
                color: Theme.textFaint
                font.pixelSize: 12
            }
            WorktreeChip { agent: dp.agent }
            Item { Layout.fillWidth: true }
        }
        KV { k: "Started"; v: dp.agent ? Fmt.dateTime(dp.agent.startedAt) : "" }
        KV { k: "Last activity"; v: dp.agent ? Fmt.ago(dp.agent.lastActivity) : "" }

        // ---- orchestrator: which workers it may spawn (live) ----------------------
        Rectangle {
            visible: dp.isOrch
            Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border; Layout.topMargin: 4
        }
        SectionHeader { visible: dp.isOrch; Layout.fillWidth: true; text: "Workers" }
        WorkerPolicyEditor {
            visible: dp.isOrch
            Layout.fillWidth: true
            agent: dp.isOrch ? dp.agent : null
            compact: true
        }
        RowLayout {
            visible: dp.isOrch
            Layout.fillWidth: true
            spacing: 8
            Text {
                Layout.preferredWidth: 92
                text: "Max workers"
                color: Theme.textFaint
                font.pixelSize: 12
            }
            Segmented {
                stretch: false
                options: [{ value: -1, label: "Default" }].concat([8, 12, 20, 32, 0].map(n => ({ value: n, label: n === 0 ? "No limit" : String(n) })))
                value: dp.agent ? dp.agent.maxWorkers : -1
                onActivated: (v) => { if (dp.agent) dp.agent.maxWorkers = v }
            }
            Item { Layout.fillWidth: true }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border; Layout.topMargin: 4 }
        SectionHeader { Layout.fillWidth: true; text: "Usage" }

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            rowSpacing: 8
            columnSpacing: 8
            Repeater {
                model: dp.agent ? [
                    { label: "Cost", value: Fmt.cost(dp.agent.costUsd) },
                    { label: "Turns", value: String(dp.agent.turnCount) },
                    { label: "Input", value: Fmt.tokens(dp.agent.inputTokens) },
                    { label: "Output", value: Fmt.tokens(dp.agent.outputTokens) },
                    { label: "Context", value: Fmt.tokens(dp.agent.contextTokens) },
                    { label: "Queued", value: String(dp.agent.queuedCount) }
                ] : []
                delegate: Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: 52
                    radius: Theme.r3
                    color: Theme.surface
                    border.color: Theme.border
                    Column {
                        x: 10
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 2
                        Text { text: modelData.label; color: Theme.textFaint; font.pixelSize: 11 }
                        Text { text: modelData.value; color: Theme.text; font.pixelSize: 15; font.weight: Font.DemiBold; font.family: Theme.fontMono }
                    }
                }
            }
        }
        // what the code index's tools saved this agent (estimate) and what its questions cost on the small model
        Rectangle {
            readonly property var s: dp.agent ? (App.codeIndex.agentSavings[dp.agent.id] || null) : null
            visible: s !== null
            Layout.fillWidth: true
            implicitHeight: codeSaved.implicitHeight + 16
            radius: Theme.r3
            color: Theme.surface
            border.color: Theme.border
            Row {
                id: codeSaved
                x: 10
                y: 8
                width: parent.width - 20
                spacing: 8
                Icon { name: "code-graph"; size: 14; color: Theme.accent; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    width: parent.width - 22
                    readonly property var s: parent.parent.s
                    text: s ? "Code index saved ≈ " + Fmt.tokens(s.tokens) + " tokens" + (s.usd > 0 ? " (≈ " + Fmt.cost(s.usd) + ")" : "")
                              + " in " + Fmt.plural(s.calls, "call")
                              + (s.spentTokens > 0 ? " · small model " + Fmt.tokens(s.spentTokens) + (s.spentUsd > 0 ? " (" + Fmt.cost(s.spentUsd) + ")" : "") : "")
                            : ""
                    color: Theme.textSecondary
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }
        }

        Rectangle {
            visible: dp.agent && dp.agent.task !== ""
            Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border; Layout.topMargin: 4
        }
        SectionHeader { visible: dp.agent && dp.agent.task !== ""; Layout.fillWidth: true; text: "Task" }
        Text {
            visible: dp.agent && dp.agent.task !== ""
            Layout.fillWidth: true
            text: dp.agent ? dp.agent.task : ""
            color: Theme.textSecondary
            font.pixelSize: 12
            wrapMode: Text.Wrap
            lineHeight: 1.25
        }

        Rectangle {
            visible: dp.agent && dp.agent.lastError !== ""
            Layout.fillWidth: true
            implicitHeight: err.implicitHeight + 16
            radius: Theme.r3
            color: Theme.alpha(Theme.danger, 0.08)
            border.color: Theme.alpha(Theme.danger, 0.3)
            Text {
                id: err
                x: 10; y: 8
                width: parent.width - 20
                text: dp.agent ? dp.agent.lastError : ""
                color: "#f3b9b9"
                font.pixelSize: 12
                font.family: Theme.fontMono
                wrapMode: Text.Wrap
            }
        }

        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.border; Layout.topMargin: 4 }
        SectionHeader { Layout.fillWidth: true; text: "Actions" }
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Btn {
                small: true
                iconName: "square-terminal"
                text: "Open in terminal"
                onClicked: Store.openInTerminalRequested(dp.agent)
            }
            Btn {
                small: true
                iconName: "copy"
                text: "Copy resume command"
                onClicked: {
                    const c = dp.agent.interactiveCommand()
                    const cmd = (c.program + " " + (c.args || []).join(" ")).trim()
                    App.copyToClipboard("cd " + c.cwd + " && " + cmd)
                    Store.toast("Command copied", cmd, "", "success")
                }
            }
        }
    }
}
