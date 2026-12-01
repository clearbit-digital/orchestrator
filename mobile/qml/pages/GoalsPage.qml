import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

SubPage {
    id: page
    title: "Goals"
    subtitle: Fmt.plural(Store.goals.length, "goal")

    Repeater {
        model: (Store.rev, Store.goals)
        Card {
            id: g
            required property var modelData
            readonly property var lead: Store.agent(modelData.agentId)
            readonly property int done: modelData.todos.filter(t => t.status === "done").length
            Layout.fillWidth: true
            Layout.leftMargin: Theme.s4
            Layout.rightMargin: Theme.s4
            Layout.topMargin: Theme.s3
            implicitHeight: gcol.implicitHeight + 2 * Theme.s4

            ColumnLayout {
                id: gcol
                anchors.fill: parent
                anchors.margins: Theme.s4
                spacing: Theme.s3
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Icon { name: "target"; size: 18; color: Theme.warning }
                    Text {
                        Layout.fillWidth: true
                        text: g.modelData.title
                        color: Theme.text
                        font.pixelSize: Theme.fsBody
                        font.weight: Font.DemiBold
                        wrapMode: Text.Wrap
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Bar { Layout.fillWidth: true; value: g.modelData.todos.length > 0 ? g.done / g.modelData.todos.length : 0; color: Theme.warning }
                    Text { text: g.done + " / " + g.modelData.todos.length; color: Theme.textMuted; font.pixelSize: Theme.fsSmall }
                }
                Flow {
                    Layout.fillWidth: true
                    spacing: Theme.s2
                    Chip {
                        icon: Icons.agentGlyph(g.lead); iconColor: Theme.agentColor(g.lead)
                        text: g.lead ? g.lead.name : ""
                        onClicked: Nav.openAgent(g.modelData.agentId)
                    }
                    Chip { icon: "folder"; text: Store.projectName(g.modelData.projectPath) }
                    Chip { visible: g.modelData.parallel; icon: "blocks"; text: "Parallel blocks" }
                    Chip { icon: "refresh"; text: g.modelData.turns + " turns" }
                }
                Repeater {
                    model: g.modelData.todos
                    RowLayout {
                        required property var modelData
                        required property int index
                        readonly property bool newBlock: !!modelData.block && (index === 0 || g.modelData.todos[index - 1].block !== modelData.block)
                        Layout.fillWidth: true
                        spacing: Theme.s3
                        Layout.topMargin: newBlock && index > 0 ? 6 : 0
                        Icon {
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: 1
                            name: modelData.status === "done" ? "check-circle" : modelData.status === "in_progress" ? "loader" : "circle"
                            size: 18
                            color: modelData.status === "done" ? Theme.success : modelData.status === "in_progress" ? Theme.busy : Theme.textDisabled
                        }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.text
                            color: modelData.status === "done" ? Theme.textMuted : Theme.textSecondary
                            font.pixelSize: Theme.fsLabel
                            font.strikeout: false
                            wrapMode: Text.Wrap
                        }
                        Text {
                            visible: !!modelData.block && parent.newBlock
                            text: "Block " + modelData.block
                            color: Theme.textFaint
                            font.pixelSize: Theme.fsCaption
                        }
                    }
                }
            }
        }
    }
}
