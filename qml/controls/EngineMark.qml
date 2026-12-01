import QtQuick
import Orchestrator

// Agent avatar: engine glyph on an engine-tinted tile; orchestrators get the gradient tile.
Item {
    id: m
    property string engine: "claude"
    property string role: "standalone"
    property int size: 24
    readonly property bool isOrch: role === "orchestrator" || role === "helper"
    readonly property bool isHelper: role === "helper"
    readonly property color tint: Theme.engineColor(engine)
    implicitWidth: size
    implicitHeight: size

    Rectangle {
        anchors.fill: parent
        radius: Theme.rad(Math.round(m.size * 0.3))
        visible: !m.isOrch
        color: Theme.alpha(m.tint, 0.15)
        border.color: Theme.alpha(m.tint, 0.3)
    }
    Rectangle {
        anchors.fill: parent
        radius: Theme.rad(Math.round(m.size * 0.3))
        visible: m.isOrch
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: m.isHelper ? Theme.accent : Theme.orchA }
            GradientStop { position: 1; color: Theme.orchB }
        }
        border.color: Theme.alpha("#ffffff", 0.18)
    }
    Icon {
        anchors.centerIn: parent
        name: Icons.engineGlyph(m.engine, m.role)
        size: Math.round(m.size * 0.62)
        color: m.isOrch ? "#ffffff" : m.tint
    }
    // engine pip on orchestrators
    Rectangle {
        visible: m.isOrch && !m.isHelper && m.size >= 20
        width: Math.max(7, Math.round(m.size * 0.32)); height: width; radius: Theme.rad(width / 2)
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: -2
        color: m.tint
        border.color: Theme.bgSidebar
        border.width: 2
    }
}
