import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// One row of a sheet: icon, label, hint, and a check / chevron / custom trailing text.
Item {
    id: o
    property string icon
    property color iconColor: Theme.textMuted
    property string text
    property string hint
    property string trailing
    property bool selected: false
    property bool chevron: false
    property bool destructive: false
    signal clicked()

    Layout.fillWidth: true
    implicitHeight: Math.max(56, col.implicitHeight + 20)
    Accessible.role: Accessible.Button
    Accessible.name: text

    Pressable { anchors.fill: parent; onClicked: o.clicked() }
    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.s6
        anchors.rightMargin: Theme.s5
        spacing: Theme.s4
        Icon {
            visible: o.icon !== ""
            name: o.icon
            size: 22
            color: o.destructive ? Theme.danger : o.iconColor
        }
        ColumnLayout {
            id: col
            Layout.fillWidth: true
            spacing: 2
            Text {
                Layout.fillWidth: true
                text: o.text
                color: o.destructive ? Theme.danger : Theme.text
                font.pixelSize: Theme.fsBody
                font.weight: o.selected ? Font.DemiBold : Font.Normal
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                visible: o.hint !== ""
                text: o.hint
                color: Theme.textMuted
                font.pixelSize: Theme.fsSmall
                wrapMode: Text.Wrap
            }
        }
        Text {
            visible: o.trailing !== ""
            text: o.trailing
            color: Theme.textFaint
            font.pixelSize: Theme.fsSmall
        }
        Icon { visible: o.selected; name: "check"; size: 20; color: Theme.accent }
        Icon { visible: o.chevron; name: "chevron-right"; size: 18; color: Theme.textFaint }
    }
}
