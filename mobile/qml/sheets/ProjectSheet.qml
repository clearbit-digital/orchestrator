import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

Sheet {
    id: s
    property var data: ({})
    title: "Projects"

    function pick(path) {
        Store.setProject(path)
        s.close()
    }

    SheetOption {
        icon: "layers"
        iconColor: Theme.textSecondary
        text: "All projects"
        hint: (Store.rev, Fmt.plural(Store.agentCountIn(""), "agent"))
        trailing: { const n = Store.attentionCountIn("", Store.rev); return n > 0 ? n + " waiting" : "" }
        selected: Store.project === ""
        onClicked: s.pick("")
    }
    Repeater {
        model: Store.projects
        Item {
            id: row
            required property var modelData
            readonly property int waiting: Store.attentionCountIn(modelData.path, Store.rev)
            Layout.fillWidth: true
            implicitHeight: 64
            Pressable { anchors.fill: parent; onClicked: s.pick(row.modelData.path) }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.s5
                anchors.rightMargin: Theme.s5
                spacing: Theme.s4
                Rectangle {
                    implicitWidth: 32; implicitHeight: 32; radius: 9
                    color: Theme.alpha(row.modelData.color, 0.18)
                    border.width: 1
                    border.color: Theme.alpha(row.modelData.color, 0.4)
                    Text { anchors.centerIn: parent; text: row.modelData.letter; color: row.modelData.color; font.pixelSize: 15; font.weight: Font.Bold }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: row.modelData.name
                        color: Theme.text
                        font.pixelSize: Theme.fsBody
                        font.weight: Store.project === row.modelData.path ? Font.DemiBold : Font.Normal
                    }
                    Text {
                        text: (row.modelData.display || row.modelData.path) + " · " + Fmt.plural(Store.agentCountIn(row.modelData.path, Store.rev), "agent")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fsSmall
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }
                }
                Rectangle {
                    visible: row.waiting > 0
                    implicitWidth: wRow.implicitWidth + 14
                    implicitHeight: 22
                    radius: 11
                    color: Theme.alpha(Theme.warning, 0.18)
                    Row {
                        id: wRow
                        anchors.centerIn: parent
                        spacing: 4
                        Icon { name: "shield-alert"; size: 12; color: Theme.warning; anchors.verticalCenter: parent.verticalCenter }
                        Text { text: row.waiting; color: Theme.warning; font.pixelSize: 12; font.weight: Font.Bold; anchors.verticalCenter: parent.verticalCenter }
                    }
                }
                Icon { visible: Store.project === row.modelData.path; name: "check"; size: 20; color: Theme.accent }
            }
        }
    }
}
