import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// An agent-initiated change to the app (expert, workflow, backlog, project context…).
Card {
    id: card
    property var agent: null
    property string category
    property string title
    property string text
    property string diff
    property string requestState: "pending"     // pending | allowed | denied
    property bool showHeader: true
    property date when: new Date()
    signal act(string action)

    accentColor: requestState === "pending" ? Theme.info : "transparent"
    implicitHeight: col.implicitHeight + 2 * Theme.s4

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        CardHeader {
            visible: card.showHeader
            agent: card.agent
            action: "Approval needed · " + card.category
            actionColor: Theme.info
            when: card.when
        }
        Text {
            Layout.fillWidth: true
            text: card.title
            color: Theme.text
            font.pixelSize: Theme.fsBody
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
        }
        Text {
            Layout.fillWidth: true
            text: card.text
            color: Theme.textMuted
            font.pixelSize: Theme.fsSmall
            wrapMode: Text.Wrap
            lineHeight: 1.2
        }
        CodeBox { Layout.fillWidth: true; visible: card.diff !== ""; text: card.diff; diff: true; maxLines: 6 }
        RowLayout {
            visible: !card.showHeader
            spacing: Theme.s2
            Icon { name: "shield-check"; size: 18; color: Theme.info }
            Text { text: "Approval needed · " + card.category; color: Theme.textSecondary; font.pixelSize: Theme.fsSmall; font.weight: Font.DemiBold }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: card.requestState === "pending"
            spacing: Theme.s2
            Btn { text: "Never"; variant: "text"; tint: Theme.textMuted; compact: true; onClicked: card.act("never") }
            Item { Layout.fillWidth: true }
            Btn { text: "Reject"; variant: "outlined"; onClicked: card.act("reject") }
            Btn { text: "Approve"; icon: "check"; tint: Theme.info; onClicked: card.act("approve") }
        }
        RowLayout {
            visible: card.requestState !== "pending"
            spacing: 6
            Icon { name: card.requestState === "denied" ? "x-circle" : "check-circle"; size: 16; color: card.requestState === "denied" ? Theme.danger : Theme.success }
            Text { text: card.requestState === "denied" ? "Rejected" : "Approved"; color: Theme.textMuted; font.pixelSize: Theme.fsSmall }
        }
    }
}
