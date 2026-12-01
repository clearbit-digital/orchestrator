import QtQuick
import QtQuick.Layouts
import OrchestratorMobile

// A tool call: one compact line; tap for the output.
Rectangle {
    id: t
    property string toolName
    property string toolKind
    property string summary
    property string output
    property string status: "done"      // running | done | error
    property bool open: false
    readonly property color tint: Theme.toolColor(toolKind)

    implicitHeight: col.implicitHeight + 16
    radius: Theme.r3
    color: Theme.surface
    border.width: 1
    border.color: status === "error" ? Theme.alpha(Theme.danger, 0.4) : Theme.borderSoft

    Pressable { anchors.fill: parent; radius: parent.radius; enabled: t.output !== ""; onClicked: t.open = !t.open }

    ColumnLayout {
        id: col
        x: 10; y: 8
        width: parent.width - 20
        spacing: 8
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                implicitWidth: 28; implicitHeight: 28; radius: 8
                color: Theme.alpha(t.tint, 0.14)
                Icon { anchors.centerIn: parent; name: Icons.tool(t.toolKind); size: 16; color: t.tint }
            }
            Text {
                Layout.maximumWidth: t.width * 0.45
                elide: Text.ElideRight
                text: t.toolName
                color: Theme.textSecondary
                font.pixelSize: Theme.fsSmall
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                text: t.summary
                color: Theme.textMuted
                font.family: Theme.fontMono
                font.pixelSize: 12
                elide: Text.ElideMiddle
            }
            Spinner { visible: t.status === "running" }
            Icon {
                visible: t.status !== "running"
                name: t.status === "error" ? "x-circle" : t.output !== "" ? (t.open ? "chevron-up" : "chevron-down") : "check"
                size: t.status === "error" ? 16 : 14
                color: t.status === "error" ? Theme.danger : Theme.textFaint
            }
        }
        CodeBox {
            visible: t.open
            Layout.fillWidth: true
            text: t.output
            diff: t.toolKind === "edit"
            maxLines: 14
            textColor: t.status === "error" ? "#ffb4b4" : Theme.codeText
        }
    }
}
