import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// A plan waiting for approval before the agent starts changing things.
Card {
    id: card
    property var agent: null
    property string text
    property string requestState: "pending"     // pending | allowed (approved) | denied (sent back)
    readonly property bool approved: requestState === "allowed" || requestState === "approved"
    property bool showHeader: true
    property bool expanded: false
    property date when: new Date()
    signal act(string action)

    accentColor: requestState === "pending" ? Theme.orch : "transparent"
    implicitHeight: col.implicitHeight + 2 * Theme.s4

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        CardHeader {
            visible: card.showHeader
            agent: card.agent
            action: "Plan ready — approve to start"
            actionColor: Theme.orch
            when: card.when
        }
        RowLayout {
            visible: !card.showHeader
            spacing: Theme.s2
            Icon { name: "clipboard-list"; size: 18; color: Theme.orch }
            Text { text: "Plan ready for review"; color: Theme.textSecondary; font.pixelSize: Theme.fsSmall; font.weight: Font.DemiBold }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: card.expanded ? plan.implicitHeight + 24 : Math.min(plan.implicitHeight + 24, 170)
            radius: Theme.r3
            color: Theme.bgInset
            border.width: 1
            border.color: Theme.borderSoft
            clip: true
            Behavior on implicitHeight { NumberAnimation { duration: Theme.dur; easing.type: Easing.OutCubic } }
            Markdown {
                id: plan
                x: 12; y: 12
                width: parent.width - 24
                markdown: card.text
                basePx: Theme.fsLabel
            }
            Rectangle {
                visible: !card.expanded && plan.implicitHeight + 24 > 170
                anchors.bottom: parent.bottom
                width: parent.width
                height: 56
                radius: Theme.r3
                gradient: Gradient {
                    GradientStop { position: 0; color: "transparent" }
                    GradientStop { position: 1; color: Theme.bgInset }
                }
            }
            Pressable { anchors.fill: parent; showState: false; onClicked: card.expanded = !card.expanded }
        }
        Text {
            visible: plan.implicitHeight + 24 > 170
            text: card.expanded ? "Show less" : "Show full plan"
            color: Theme.accent
            font.pixelSize: Theme.fsSmall
            font.weight: Font.DemiBold
            Pressable { anchors.fill: parent; anchors.margins: -10; showState: false; onClicked: card.expanded = !card.expanded }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: card.requestState === "pending"
            spacing: Theme.s2
            Item { Layout.fillWidth: true }
            Btn { text: "Keep planning"; variant: "outlined"; onClicked: card.act("reject") }
            Btn { text: "Approve"; icon: "check"; tint: Theme.orch; onClicked: card.act("approve") }
        }
        RowLayout {
            visible: card.requestState !== "pending"
            spacing: 6
            Icon { name: card.approved ? "check-circle" : "pencil"; size: 16; color: card.approved ? Theme.success : Theme.textMuted }
            Text { text: card.approved ? "Approved — implementing" : "Sent back to keep planning"; color: Theme.textMuted; font.pixelSize: Theme.fsSmall }
        }
    }
}
