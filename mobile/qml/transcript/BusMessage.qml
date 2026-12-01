import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// Side-channel message between agents (task, question, reply, message).
Rectangle {
    id: b
    property string fromName
    property string toName
    property string text
    property string msgKind: "message"
    readonly property color tint: Theme.msgKindColor(msgKind)

    implicitHeight: col.implicitHeight + 20
    radius: Theme.r3
    color: Theme.alpha(tint, 0.06)
    border.width: 1
    border.color: Theme.alpha(tint, 0.25)

    Rectangle { x: 0; y: 10; width: 3; height: parent.height - 20; radius: 1.5; color: b.tint }
    ColumnLayout {
        id: col
        x: 14; y: 10
        width: parent.width - 26
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Icon { name: Icons.msgKind(b.msgKind); size: 14; color: b.tint }
            Text { text: Theme.msgKindLabel(b.msgKind); color: b.tint; font.pixelSize: Theme.fsCaption; font.weight: Font.DemiBold }
            Text {
                Layout.fillWidth: true
                text: b.fromName + "  →  " + b.toName
                color: Theme.textMuted
                font.pixelSize: Theme.fsCaption
                elide: Text.ElideRight
            }
        }
        Markdown {
            Layout.fillWidth: true
            markdown: b.text
            basePx: Theme.fsLabel
            color: Theme.textSecondary
        }
    }
}
