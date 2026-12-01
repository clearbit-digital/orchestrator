import QtQuick
import QtQuick.Layouts
import Orchestrator

// ExitPlanMode: review the proposed plan, approve it or keep planning (with feedback).
Rectangle {
    id: pc
    property var agent: null
    property string requestId
    property string permissionState: "pending"
    property string plan: ""
    readonly property bool pending: permissionState === "pending"
    property bool expanded: pending
    property bool giveFeedback: false
    readonly property int clampHeight: 360

    implicitHeight: col.implicitHeight + 28
    radius: Theme.r5
    color: pending ? Theme.alpha(Theme.orch, 0.06) : Theme.surface
    border.color: pending ? Theme.alpha(Theme.orch, 0.45) : Theme.border

    ColumnLayout {
        id: col
        x: 14
        y: 14
        width: parent.width - 28
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                text: pc.pending ? "Plan ready for review" : pc.permissionState === "allowed" ? "Plan approved" : "Kept planning"
                color: Theme.text
                font.pixelSize: 14
                font.weight: Font.DemiBold
            }
            Badge {
                text: pc.pending ? "Plan mode" : pc.permissionState === "allowed" ? "Approved" : "Revising"
                tint: pc.pending ? Theme.orch : pc.permissionState === "allowed" ? Theme.success : Theme.textMuted
                iconName: pc.pending ? "list-checks" : pc.permissionState === "allowed" ? "check" : "pencil"
            }
            Item { Layout.fillWidth: true }
            ChipButton {
                visible: !pc.pending
                text: pc.expanded ? "Hide plan" : "Show plan"
                iconName: pc.expanded ? "chevron-up" : "chevron-down"
                onClicked: pc.expanded = !pc.expanded
            }
        }

        Rectangle {
            visible: pc.expanded
            Layout.fillWidth: true
            implicitHeight: Math.min(md.implicitHeight + 28, planExpanded ? 100000 : pc.clampHeight)
            property bool planExpanded: false
            readonly property bool clamped: md.implicitHeight + 28 > pc.clampHeight
            radius: Theme.r3
            color: Theme.bg
            border.color: Theme.border
            clip: true
            MarkdownView {
                id: md
                x: 14
                y: 14
                width: parent.width - 28
                markdown: pc.plan
            }
            Rectangle {
                visible: parent.clamped && !parent.planExpanded
                anchors.bottom: parent.bottom
                width: parent.width
                height: 56
                gradient: Gradient {
                    GradientStop { position: 0; color: Theme.alpha(Theme.bg, 0) }
                    GradientStop { position: 0.7; color: Theme.bg }
                }
            }
            ChipButton {
                visible: parent.clamped
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 6
                text: parent.planExpanded ? "Collapse" : "Show full plan"
                iconName: parent.planExpanded ? "chevron-up" : "chevron-down"
                onClicked: parent.planExpanded = !parent.planExpanded
            }
        }

        RowLayout {
            visible: pc.pending && !pc.giveFeedback
            Layout.fillWidth: true
            spacing: 8
            Btn {
                variant: "primary"
                iconName: "check"
                text: "Approve plan"
                tipText: "Leave plan mode and start implementing"
                onClicked: if (pc.agent) pc.agent.respondPermission(pc.requestId, "allow", "")
            }
            Btn {
                iconName: "pencil"
                text: "Keep planning"
                onClicked: { pc.giveFeedback = true; feedback.forceActiveFocus() }
            }
            Item { Layout.fillWidth: true }
            Text {
                text: "The agent is waiting for your decision"
                color: Theme.textFaint
                font.pixelSize: 12
            }
        }

        RowLayout {
            visible: pc.pending && pc.giveFeedback
            Layout.fillWidth: true
            spacing: 8
            Field {
                id: feedback
                Layout.fillWidth: true
                placeholderText: "What should change? (optional)"
                onAccepted: send.clicked()
                Keys.onEscapePressed: pc.giveFeedback = false
            }
            Btn {
                id: send
                variant: "tinted"
                tint: Theme.orch
                iconName: "send"
                text: "Keep planning"
                onClicked: if (pc.agent) pc.agent.respondPermission(pc.requestId, "deny", feedback.text.trim())
            }
            Btn { variant: "ghost"; text: "Cancel"; onClicked: pc.giveFeedback = false }
        }
    }
}
