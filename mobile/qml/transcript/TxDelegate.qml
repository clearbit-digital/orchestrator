import QtQuick
import OrchestratorMobile

// One transcript row; picks the view for its kind. Roles are the TranscriptModel's (the server's
// transcripts, and the sample ones in Mock.qml).
Item {
    id: row
    required property int index
    required property string kind
    required property string text
    required property string toolName
    required property string toolKind
    required property string toolSummary
    required property string toolOutput
    required property string toolStatus
    required property var toolDetail
    required property string fromName
    required property string toName
    required property string requestId
    required property string permissionState
    required property bool streaming
    required property var meta
    required property var timestamp
    property var agent: null

    readonly property var m: meta || ({})
    readonly property var d: toolDetail || ({})
    // permission requests that are really a plan, a question for you, or an approval
    readonly property string request: kind !== "permission" ? ""
                                    : toolName === "ExitPlanMode" ? "plan" : toolName === "AskUserQuestion" ? "ask"
                                    : toolKind === "approval" ? "approval" : "permission"
    // answered here, not sent yet (Undo still possible): show it answered
    readonly property string requestState: Store.requestState(requestId, permissionState, Store.rev)

    width: ListView.view ? ListView.view.width : 0
    implicitHeight: loader.implicitHeight + loader.y + 6

    Loader {
        id: loader
        y: 6
        x: Theme.s4
        width: parent.width - 2 * Theme.s4
        sourceComponent: {
            switch (row.kind) {
            case "user": return user
            case "assistant": return assistant
            case "thinking": return thinking
            case "tool": return tool
            case "bus": return bus
            case "permission":
                return row.request === "plan" ? plan : row.request === "ask" ? ask : row.request === "approval" ? approval : permission
            case "result": return result
            case "error": return errorRow
            default: return system
            }
        }
    }

    Component {
        id: user
        UserBubble {
            text: row.text
            meta: row.m.note || (row.m.queued ? "Queued — sent when this turn ends" : "")
            when: row.timestamp
        }
    }
    Component {
        id: assistant
        Column {
            spacing: 8
            Markdown { width: parent.width; visible: row.text !== ""; markdown: row.text }
            TypingDots { visible: row.streaming; leftPadding: 2 }
        }
    }
    Component { id: thinking; ThinkingRow { text: row.text } }
    Component {
        id: tool
        ToolRow {
            toolName: row.toolName; toolKind: row.toolKind; summary: row.toolSummary
            output: row.toolOutput; status: row.toolStatus
        }
    }
    Component {
        id: bus
        BusMessage {
            fromName: row.fromName === "user" ? "you" : row.fromName
            toName: row.toName === "user" ? "you" : row.toName
            text: row.text
            msgKind: row.m.msgKind || "message"
        }
    }
    Component {
        id: permission
        PermissionCard {
            agent: row.agent
            showHeader: false
            toolName: row.toolName; toolKind: row.toolKind; summary: row.toolSummary; description: row.text
            diff: { Store.rev; const a = Store.attentionByRequest(row.requestId); return a && a.diff ? a.diff : "" }
            requestState: row.requestState
            onAct: (action) => row.resolve(action)
        }
    }
    Component {
        id: plan
        PlanCard {
            agent: row.agent
            showHeader: false
            text: String(row.d.plan || row.toolSummary || row.text)
            requestState: row.requestState
            onAct: (action) => row.resolve(action)
        }
    }
    Component {
        id: ask
        AskCard {
            agent: row.agent
            showHeader: false
            questions: row.d.questions || []
            requestState: row.requestState
            onAnswered: (answers) => row.resolve("answer", answers)
            onDeclined: row.resolve("decline")
        }
    }
    Component {
        id: approval
        ApprovalCard {
            agent: row.agent
            showHeader: false
            category: row.d.categoryLabel || row.d.category || "Change"
            title: row.toolSummary
            text: row.text
            diff: { Store.rev; const a = Store.attentionByRequest(row.requestId); return a && a.diff ? a.diff : "" }
            requestState: row.requestState
            onAct: (action) => row.resolve(action)
        }
    }
    Component {
        id: result
        Item {
            implicitHeight: 32
            Rectangle {
                anchors.centerIn: parent
                width: resRow.implicitWidth + 24
                height: 28
                radius: 14
                color: Theme.alpha(Theme.success, 0.1)
                Row {
                    id: resRow
                    anchors.centerIn: parent
                    spacing: 6
                    Icon { name: "check-circle"; size: 14; color: Theme.success; anchors.verticalCenter: parent.verticalCenter }
                    Text { text: row.resultText; color: Theme.textMuted; font.pixelSize: Theme.fsCaption; anchors.verticalCenter: parent.verticalCenter }
                }
            }
        }
    }
    Component {
        id: errorRow
        Text {
            text: row.text
            color: Theme.danger
            font.pixelSize: Theme.fsSmall
            wrapMode: Text.Wrap
            topPadding: 4
            bottomPadding: 4
        }
    }
    Component {
        id: system
        Text {
            text: row.text
            horizontalAlignment: Text.AlignHCenter
            color: Theme.textFaint
            font.pixelSize: Theme.fsCaption
            wrapMode: Text.Wrap
            topPadding: 4
            bottomPadding: 4
        }
    }

    // end of a turn: "Done in 48s · $0.03 · 61k in · 1.9k out"
    readonly property string resultText: {
        if (text !== "") return text
        const p = []
        if (m.durationMs !== undefined) p.push("Done in " + Math.max(1, Math.round(m.durationMs / 1000)) + "s")
        if (m.costUsd !== undefined) p.push(Fmt.money(m.costUsd))
        if (m.inputTokens !== undefined) p.push(Fmt.tokens(m.inputTokens) + " in")
        if (m.outputTokens !== undefined) p.push(Fmt.tokens(m.outputTokens) + " out")
        return p.length > 0 ? p.join(" · ") : "Done"
    }

    function resolve(action, payload) {
        const it = Store.attentionByRequest(row.requestId)
        if (!it) return
        const undo = Store.resolve(it.id, action, payload)
        Nav.snack(action === "deny" ? "Denied" : action === "reject" ? "Sent back to keep planning" : action === "approve" ? "Approved"
                  : action === "answer" ? "Answer sent" : action === "decline" ? "Declined" : action === "never" ? "Won't ask again" : "Allowed",
                  undo ? "Undo" : "", undo)
    }
}
