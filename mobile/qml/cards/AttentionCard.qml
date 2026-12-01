import QtQuick
import OrchestratorMobile

// One inbox item; slides away when answered, then resolves it (with Undo in the snackbar).
Item {
    id: w
    property var item
    readonly property var agent: item ? Store.agent(item.agentId) : null
    readonly property date when: item && item.when ? item.when : new Date()
    property bool leaving: false

    implicitHeight: leaving ? 0 : loader.implicitHeight
    opacity: leaving ? 0 : 1
    clip: leaving
    Behavior on implicitHeight { enabled: w.leaving; NumberAnimation { duration: Theme.dur; easing.type: Easing.InOutCubic } }
    Behavior on opacity { NumberAnimation { duration: Theme.durFast } }
    // the list recycles delegates: start fresh when this card is handed a different request
    onItemChanged: { leaving = false; doneTimer.stop() }

    function act(action, payload) {
        leaving = true
        doneTimer.action = action
        doneTimer.payload = payload === undefined ? "" : payload
        doneTimer.start()
    }
    Timer {
        id: doneTimer
        property string action
        property var payload
        interval: Theme.dur
        onTriggered: {
            const it = w.item
            const msg = w.message(it, action)
            const undo = Store.resolve(it.id, action, payload)   // rebuilds the list: this delegate goes away
            Nav.snack(msg, undo ? "Undo" : "", undo)
        }
    }
    function message(it, action) {
        const who = agent ? agent.name : ""
        switch (it.type) {
        case "permission": return (action === "deny" ? "Denied " : "Allowed ") + it.tool + " for " + who + (action === "always" ? " for this session" : "")
        case "ask": return action === "decline" ? "Declined " + who + "'s question" : "Answer sent to " + who
        case "plan": return action === "approve" ? "Plan approved — " + who + " is implementing" : who + " keeps planning"
        case "spawn": return action === "decline" ? "Declined the proposed workers" : "Starting workers for " + who
        case "question": return "Answer sent to " + it.fromName
        case "approval": return action === "approve" ? "Approved" : action === "never" ? "Won't ask again" : "Rejected"
        default: return "Done"
        }
    }

    Loader {
        id: loader
        width: parent.width
        sourceComponent: {
            switch (w.item ? w.item.type : "") {
            case "permission": return permission
            case "question": return question
            case "ask": return ask
            case "plan": return plan
            case "spawn": return spawn
            case "approval": return approval
            default: return null
            }
        }
    }
    Component {
        id: permission
        PermissionCard {
            agent: w.agent; when: w.when
            toolName: w.item.tool; toolKind: w.item.toolKind; summary: w.item.summary
            description: w.item.description; diff: w.item.diff || ""
            onAct: (a) => w.act(a)
        }
    }
    Component {
        id: question
        QuestionCard {
            agent: w.agent; when: w.when
            fromName: w.item.fromName; toName: w.item.toName; text: w.item.text
            suggestions: w.item.suggestions || []
            onAnswered: (t) => w.act("answer", t)
        }
    }
    Component {
        id: ask
        AskCard { agent: w.agent; when: w.when; questions: w.item.questions; onAnswered: (answers) => w.act("answer", answers); onDeclined: w.act("decline") }
    }
    Component {
        id: plan
        PlanCard { agent: w.agent; when: w.when; text: w.item.text; onAct: (a) => w.act(a) }
    }
    Component {
        id: spawn
        SpawnCard { agent: w.agent; when: w.when; workers: w.item.workers; onAct: (a) => w.act(a) }
    }
    Component {
        id: approval
        ApprovalCard {
            agent: w.agent; when: w.when
            category: w.item.categoryLabel || w.item.category; title: w.item.title; text: w.item.text; diff: w.item.diff || ""
            onAct: (a) => w.act(a)
        }
    }
}
