import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// A tool permission request: what will run, Deny / Allow.
Card {
    id: card
    property var agent: null
    property string toolName
    property string toolKind
    property string summary
    property string description
    property string diff
    property string requestState: "pending"       // pending | allowed | denied
    property bool showHeader: true
    property date when: new Date()
    signal act(string action)

    accentColor: requestState === "pending" ? Theme.warning : "transparent"
    implicitHeight: col.implicitHeight + 2 * Theme.s4

    ColumnLayout {
        id: col
        anchors.fill: parent
        anchors.margins: Theme.s4
        spacing: Theme.s3

        CardHeader {
            visible: card.showHeader
            agent: card.agent
            action: "Wants to " + (card.toolKind === "bash" ? "run a command" : card.toolKind === "edit" ? "edit a file"
                                   : card.toolKind === "write" ? "create a file" : "use " + card.toolName)
            actionColor: Theme.warning
            when: card.when
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.s2
            Icon { name: "shield-alert"; size: 18; color: Theme.warning; visible: !card.showHeader }
            Icon { name: Icons.tool(card.toolKind); size: 16; color: Theme.toolColor(card.toolKind) }
            Text {
                Layout.maximumWidth: card.width * 0.45
                elide: Text.ElideRight
                text: card.toolName
                color: Theme.textSecondary
                font.pixelSize: Theme.fsSmall
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                visible: card.diff !== "" || card.toolKind !== "bash"
                text: card.summary
                color: Theme.textMuted
                font.family: Theme.fontMono
                font.pixelSize: Theme.fsSmall
                elide: Text.ElideMiddle
            }
            Item { Layout.fillWidth: true; visible: !(card.diff !== "" || card.toolKind !== "bash") }
        }
        CodeBox {
            Layout.fillWidth: true
            visible: card.diff !== "" || card.toolKind === "bash"
            text: card.diff !== "" ? card.diff : "$ " + card.summary
            diff: card.diff !== ""
            maxLines: 6
        }
        Text {
            Layout.fillWidth: true
            visible: card.description !== ""
            text: card.description
            color: Theme.textMuted
            font.pixelSize: Theme.fsSmall
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            visible: card.requestState === "pending"
            spacing: Theme.s2
            IconButton { icon: "more"; label: "More options"; onClicked: Nav.openSheet("permission", { agentId: card.agent ? card.agent.id : "", act: card.act, toolName: card.toolName }) }
            Item { Layout.fillWidth: true }
            Btn { text: "Deny"; variant: "outlined"; onClicked: card.act("deny") }
            Btn { text: "Allow"; icon: "check"; onClicked: card.act("allow") }
        }
        RowLayout {
            visible: card.requestState !== "pending"
            spacing: 6
            Icon { name: card.requestState === "denied" ? "x-circle" : "check-circle"; size: 16; color: card.requestState === "denied" ? Theme.danger : Theme.success }
            Text {
                text: card.requestState === "denied" ? "Denied" : "Allowed"
                color: Theme.textMuted
                font.pixelSize: Theme.fsSmall
            }
        }
    }
}
