import QtQuick
import QtQuick.Layouts
import Orchestrator

// Permission request: Allow / Always allow / Deny (with optional note).
TxRow {
    id: it
    required property string itemId
    required property string requestId
    required property string permissionState
    required property string toolName
    required property string toolKind
    required property string toolSummary
    required property var toolDetail
    required property var timestamp
    required property var meta
    required property string text

    readonly property var d: toolDetail || ({})
    readonly property bool isQuestion: toolName === "AskUserQuestion"
    readonly property bool isPlan: toolName === "ExitPlanMode"
    readonly property bool isApproval: toolKind === "approval"
    readonly property bool special: isQuestion || isPlan || isApproval
    readonly property bool pending: permissionState === "pending"
    readonly property bool allowed: permissionState === "allowed"
    property bool denying: false

    function decide(decision, note) {
        if (!agent) return
        agent.respondPermission(requestId, decision, note || "")
        denying = false
    }

    padTop: pending || special ? 10 : 4
    padBottom: pending || special ? 10 : 4
    gutterIcon: isApproval ? (pending ? "shield-check" : allowed ? "shield-check" : "shield")
              : isQuestion ? "help-circle" : isPlan ? "list-checks" : pending ? "shield-alert" : allowed ? "shield-check" : "shield"
    gutterTint: isApproval ? (pending ? Theme.accent : allowed ? Theme.success : Theme.danger)
              : isQuestion ? Theme.accent : isPlan ? Theme.orch : pending ? Theme.warning : allowed ? Theme.success : Theme.danger
    gutterOffset: isApproval && !pending ? 4 : special || pending ? 12 : 3

    // ---- app change approvals -----------------------------------------------------
    ApprovalCard {
        visible: it.isApproval
        width: parent.width
        height: visible ? implicitHeight : 0
        agent: it.agent
        requestId: it.requestId
        permissionState: it.permissionState
        title: it.toolSummary
        summary: it.text
        detail: it.d
        meta: it.meta || ({})
    }

    // ---- ExitPlanMode -----------------------------------------------------------
    PlanCard {
        visible: it.isPlan
        width: parent.width
        height: visible ? implicitHeight : 0
        agent: it.agent
        requestId: it.requestId
        permissionState: it.permissionState
        plan: it.d.plan || it.toolSummary || ""
    }

    // ---- AskUserQuestion ------------------------------------------------------
    QuestionCard {
        visible: it.isQuestion
        width: parent.width
        height: visible ? implicitHeight : 0
        agent: it.agent
        requestId: it.requestId
        permissionState: it.permissionState
        questions: it.d.questions || []
        answers: it.meta && it.meta.answers ? it.meta.answers : ({})
    }

    // ---- resolved: compact line ----------------------------------------------
    Item {
        visible: !it.pending && !it.special
        width: parent.width
        height: visible ? 30 : 0
        Row {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 8
            Text {
                text: it.allowed ? "Allowed" : "Denied"
                color: it.allowed ? Theme.success : Theme.danger
                font.pixelSize: 13
                font.weight: Font.DemiBold
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                width: Math.min(implicitWidth, it.innerWidth * 0.4)
                text: it.toolName
                color: Theme.textSecondary
                font.pixelSize: 13
                font.weight: Font.Medium
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: Fmt.oneLine(it.toolSummary)
                color: Theme.textMuted
                font.pixelSize: 12
                font.family: Theme.fontMono
                elide: Text.ElideMiddle
                width: Math.min(implicitWidth, it.innerWidth - 160)
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    // ---- pending: decision card -------------------------------------------------
    Rectangle {
        visible: it.pending && !it.special
        width: parent.width
        height: visible ? pc.implicitHeight + 28 : 0
        radius: Theme.r5
        color: Theme.alpha(Theme.warning, 0.055)
        border.color: Theme.alpha(Theme.warning, 0.42)

        ColumnLayout {
            id: pc
            x: 14
            y: 14
            width: parent.width - 28
            spacing: 10

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text {
                    text: "Permission required"
                    color: Theme.text
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                }
                Badge {
                    text: it.toolName
                    tint: Theme.warning
                    iconName: Icons.tool(it.toolKind)
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignRight
                    text: it.agent ? it.agent.name + " is paused" : ""
                    color: Theme.textFaint
                    font.pixelSize: 12
                    elide: Text.ElideLeft
                }
            }

            Text {
                visible: !!it.d.description
                Layout.fillWidth: true
                text: it.d.description || ""
                color: Theme.textSecondary
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }

            Rectangle {
                visible: it.toolKind !== "edit" || it.d.old_string === undefined
                Layout.fillWidth: true
                implicitHeight: cmd.implicitHeight + 18
                radius: Theme.r3
                color: Theme.bgInset
                border.color: Theme.border
                Text {
                    id: cmd
                    x: 12
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - 24
                    textFormat: Text.StyledText
                    text: it.toolKind === "bash"
                          ? "<span style='color:" + Theme.success + "'>$</span> " + Ui.escapeHtml(it.d.command || it.toolSummary)
                          : Ui.escapeHtml(it.d.file_path ? App.shortenPath(it.d.file_path) : (it.d.url || it.toolSummary))
                    color: Theme.text
                    font.family: Theme.fontMono
                    font.pixelSize: 13
                    wrapMode: Text.WrapAnywhere
                }
            }

            DiffView {
                visible: it.toolKind === "edit" && it.d.old_string !== undefined
                Layout.fillWidth: true
                before: it.d.old_string || ""
                after: it.d.new_string || ""
                path: it.d.file_path || ""
                maxLines: 16
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 2
                spacing: 8
                visible: !it.denying
                Btn {
                    variant: "primary"
                    iconName: "check"
                    text: "Allow"
                    onClicked: it.decide("allow")
                }
                Btn {
                    text: "Always allow"
                    tipText: "Allow " + it.toolName + " for the rest of this session"
                    onClicked: it.decide("allowAlways")
                }
                Btn {
                    variant: "danger"
                    iconName: "x"
                    text: "Deny"
                    onClicked: it.decide("deny")
                }
                Btn {
                    variant: "ghost"
                    text: "Deny with note…"
                    onClicked: { it.denying = true; note.forceActiveFocus() }
                }
                Item { Layout.fillWidth: true }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                visible: it.denying
                Field {
                    id: note
                    Layout.fillWidth: true
                    placeholderText: "Tell " + (it.agent ? it.agent.name : "the agent") + " what to do instead…"
                    onAccepted: it.decide("deny", text)
                    Keys.onEscapePressed: it.denying = false
                }
                Btn { variant: "danger"; text: "Deny"; onClicked: it.decide("deny", note.text) }
                Btn { variant: "ghost"; text: "Cancel"; onClicked: it.denying = false }
            }
        }
    }
}
