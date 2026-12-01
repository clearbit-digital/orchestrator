import QtQuick
import OrchestratorMobile

// Agent avatar: engine / role glyph on a tinted tile, status dot in the corner.
Item {
    id: av
    property var agent: null
    property string status: agent ? agent.status : ""
    property int size: 44
    property bool showStatus: true
    readonly property color tint: agent ? Theme.agentColor(agent) : Theme.textMuted

    implicitWidth: size
    implicitHeight: size

    Rectangle {
        anchors.fill: parent
        radius: av.size * 0.3
        color: Theme.alpha(av.tint, 0.15)
        border.width: 1
        border.color: Theme.alpha(av.tint, 0.28)
        Icon {
            anchors.centerIn: parent
            name: Icons.agentGlyph(av.agent)
            size: Math.round(av.size * 0.5)
            color: av.tint
        }
    }
    StatusDot {
        visible: av.showStatus && av.status !== ""
        status: av.status
        dotSize: av.size >= 40 ? 10 : 8
        x: parent.width - width + 3
        y: parent.height - height + 3
    }
}
